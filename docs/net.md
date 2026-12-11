# The RTS network protocol in openRTS

Stage 1 of the multiplayer plan (`roadmap.md`, "6. Multiplayer"): the RTS
protocol without a network. The packages are catalogued in
`reverse/multiplayer-protocol.md`; this is what openRTS does with them.

## The libraries

| Target | What it holds |
|---|---|
| `openrts_net` | the wire format, the package names, the startup snapshot. No simulation, no sockets |
| `openrts_net_world` | a snapshot in openRTS terms: junctions, signal overrides, where trains stand |

### The wire format (`openrts/net/wire.hpp`)

- A package is a `u16` id, a `u32` length that counts these six bytes, then
  its body. Packages nest inside bodies. Fields are little-endian.
- `split_frames()` cuts data into packages and stops at the first header
  that does not fit, saying where.
- `WireReader` reads fields in order; reading past the end sets `ok()`
  false and returns zeros, so a parser checks once at the end.
- `WireWriter` writes fields; `begin()` / `end()` wrap a package and fill in
  its length when it closes.
- **Strings.** A length in UTF-16 units (`u32` or `u16`), the units, then a
  zero unit. A length of 0 has neither: an empty second name in
  `0x461A` is four zero bytes.

### Package names (`openrts/net/packages.hpp`)

`enum class Package` with the names of the catalogue
(`reverse/multiplayer-protocol.md`, "Package names"). `package_name(id,
parent)` gives a name for printing; the parent tells `train_cars` /
`train_car` inside `train_add` from `uncouple` / `couple`.

### The startup snapshot (`openrts/net/snapshot.hpp`)

What a server sends a player after its login, and what the RTS client saves
as `RTS/multdata` and replays from.

- `read_snapshot()` takes the packages one by one into a `Snapshot`: time of
  day, junctions, signal heads, substations and phases, section sources,
  piece supplies, trains (cars, position, standing, assignment, names,
  brakes, route length, cargo, derailment), user records and player
  positions. Packages it does not model stay in `other`, in order.
- A package that does not parse, or a position for a train the snapshot
  has not got, is a problem; the package is kept in `other`.
- `write_snapshot()` writes it in the order the RTS server sends it. The
  `multdata` of the live session of 2026-11-05 writes back byte for byte.

**How the snapshot names things** (CONFIRMED against Kuban: all 555
junctions, all 1 951 signal heads and the three trains fit):

| Package | Field | In openRTS |
|---|---|---|
| `0x460A` junction | index | the TDB node number − 1 (the client reads its node table at the index; `0x4603` reads it at node − 1) |
| `0x460C` signal head | index | the head's TDB `SignalItem` (`TrItemId`); openRTS heads carry it as `track_item` |
| `0x4603` train position | node, offset, direction | the train's **rear** end on a TDB vector node; direction 0 faces along the node (the offset grows ahead), 1 against it |
| `0x4604` car position | offset | the car's middle, metres ahead of the rear end; car 0 has the largest |

The front of car 0, where openRTS places a train, is the rear end moved
ahead by car 0's offset and half its length (`front_distance()`; RTS does
the same in `0x4606`, `0x4C3DE0`).

### The snapshot in openRTS terms (`openrts/net/world.hpp`)

- `apply_junctions()` throws each junction the snapshot names; one that is
  no junction node or has no such branch is a problem.
- `apply_signals()` gives each head the snapshot names its aspect, drawing
  state and speed as an override: the server decides signals, an RTS
  client only shows them.
- `train_front()` walks from the rear end to the front of car 0 along the
  junctions as they stand, so junctions go first.
- `car_file()` turns a car's `folder\name.eng` into a consist entry's
  folder, name and kind.

## The tool: `openrts-net-dump`

```text
openrts-net-dump <snapshot> [--packages] [--root <game folder> --route <name>]
```

- Prints the snapshot as a world: time, junctions, aspects, electrification,
  trains with their cars and positions, players. `--packages` lists the
  packages first.
- Writes it back and says whether the bytes are the same.
- With `--route` checks it against the route: every junction, every head
  (a TDB signal item that a world signal shows), every train's front on the
  track, every car file installed, every piece supply's node.
- Exits with 1 when anything does not fit.

## The viewer: `--mp-snapshot <file>`

```text
openrts_viewer --window --route Kuban_RTS --root <game folder> --mp-snapshot <game folder>/RTS/multdata
```

- The time of day comes from the snapshot unless `--time` is given.
- The junctions are thrown, the trains put on the track (as a situation
  puts them back), the client's own train driven; the rest stand.
- The heads get the snapshot's aspects once the signals have loaded. They
  are overrides: the heads keep them, as an RTS client keeps what its
  server sends.

**Not applied yet:** electrification (substations, section sources, piece
supplies), chocks and handbrakes from the car flags, cargo, derailments,
track objects, weather. The snapshot reads them; the viewer leaves them.

## Watching a game: `--mp-connect` (stage 2, the observer)

```text
openrts_viewer --window --mp-connect 127.0.0.1:800 --mp-nick openRTS --root <game folder>
```

Or from the start menu, the "Network game" tab: the server's address and
the nick, then "Connect". `--spawn cab` (the tab's "Start at: In the cab")
seats the player at the desk when the dispatcher assigns the train;
without it the camera follows the train from above.

- **The route is the server's.** The login reply names it by its `.trk`'s
  RouteID in lower case, as `rts_server.exe` does: the folder of that name
  (its own spelling taken from the installation), else the folder whose
  RouteID it is (since 2026-11-23: a route folder "Suojarvi V2" has the
  RouteID `suojarvi`, and was not found), with its
  season and weather. `--route` is not needed; one that names another
  route is overridden, `--season` / `--weather` win over the server's. A
  route the installation does not have stops the game before the wait.
- **The start menu follows the join.** The game writes one line
  `status: <word> [detail]` to its console (`openrts.log` when the menu
  runs it) at each step, and the menu shows it:

  | Line | Step |
  |---|---|
  | `connecting <address>` | the connection and the login |
  | `waiting <route>` | logged in, waiting for a train from the dispatcher |
  | `loading` | a train assigned: the world, then the route |
  | `playing` | the window opens |
  | `unreachable` | no connection |
  | `refused nick` / `full` / `version` / `console` / `password` / `<code>` | the server refused the login (`0x4701` / `0x4702` / `0x4705` / `0x4702` to a dispatcher's console from another computer / `0x4707` a wrong dispatcher password / another) |
  | `closed`, `no-world`, `timeout` | the server closed, would not send the world (`0x4703`), no train in 30 minutes |
  | `no-route <route>` | the server's route is not installed |

  A failed join ends the game with code 9 (`no-route`: 2, a content
  problem). While the game connects or waits, the menu's "Cancel" ends
  it; the server sees the connection close.

**The connection** (`openrts/net/connection.hpp`, `RtsConnection`):
- TCP to "host:port" (port 800 when none is given); the login `0x4600` with
  the protocol version 101 and the nick (1 to 15 characters).
- The reply has no length field: `0x4600`, the version, the description,
  season and weather, the route id and four counts; or a code alone
  (`0x4701` nick in use, `0x4702` no new players, `0x4705` another
  version; openRTS's server to a dispatcher's console: `0x4707` a wrong
  password, server.md).
- Then a thread reads whole packages into a queue the main loop takes.
  When the socket closes it queues a `server_down` of its own, as
  `rts1.exe` does. The game then shows "Сервер отключился" in the middle
  of the screen and goes back to the menu in 15 s (exit code 10, the menu
  says "Сервер остановлен: сетевая игра окончена"), at once with its
  button, or stays to look round the world.
- Closing the window closes the connection first, while the GPU is still
  up: the reader thread waits in `recv`, and a graphics layer that hooks it
  (ReShade) is unloaded with the device. Returning into it crashed the
  viewer on closing until 2026-11-06.

**Joining:**
1. The viewer logs in, opens the server's route and says on the console
   that it waits for a train.
2. **The dispatcher assigns it one** on the console (ТЧД). The server sends
   the world only to a player with a train (reverse: `0x44ECAC` sets the
   user's `+41`; without it `0x4608` gets `0x4703`).
3. On the assignment (`train_assign`, mine) it asks for the snapshot
   (`0x4608`) and takes the packages from the empty `0x4600` to `0x4608`.
4. The route scene comes up with the snapshot's time, junctions, signals
   and trains.

**In play** (`viewer/src/net_session.cpp`, the packages from
`openrts/net/play.hpp`):
- the time of day (`time`), junctions (`junction`, set the server's way even
  where a train here holds them), signal heads (`signal_head`, overrides);
- trains: `train_add`, `train_pos` / `train_pos_forced`, `train_stands`,
  `train_remove` (off the track or deleted), `train_info`;
- the dispatcher's messages, pause and `server_down` on the console.

**Remote trains** (`net::RemoteMotion`): every train is another client's
or the server's. It is put on the track as a train that is never
simulated (`TrainView::add_remote`) and moved along the track
(`Train::shift`, which turns the wheels too):
- **Drawn behind:** one package interval (measured: 1.5 s for players,
  0.5 s for TRAFFIC) and a margin of 0.25 s for a package that comes late.
  Positions RTS sends out of turn (stopping, starting: 0.06 s after the
  last) do not count for the interval.
- **Between two positions** the train follows a curve through the speeds
  the packages give (Hermite), not a straight line: the speed runs on from
  one package to the next instead of jumping at each. Replayed from the
  live capture of 2026-11-05 at 60 Hz, the largest acceleration drawn fell
  from 27-62 m/s² (the straight line's speed steps) to 0.5-1.2 m/s².
- **The drawing clock** catches up a delay that changed at most 10 %
  faster or slower than real time, instead of jumping.
- Past the last position the train goes on at its speed for one more
  interval and stops where `train_stands` says. A position the track does
  not join to the last one puts the train there when it is due.
- **A car whose files are not here** (since 2026-12-05, testers: the
  ДСП's console showed no train whose locomotive its computer lacked; such
  a train had not been put on the track at all): it stands in as a plain
  freight car of the size and mass the server gives it
  (`formats::stand_in_wagon`), drawn as a dark see-through box of that
  size (`renderer/car_box_shape.hpp`, `<w>x<h>x<l>.carbox`: black, its
  alpha 210, which dims what is behind it by about two thirds, as a
  blended primitive's alpha is its coverage too). The log names each such
  car ("…is not here…: a dark box of its size in its place"). Checked
  with a server putting the D1-770 on Kuban and the console joining from
  an installation without its folder: four boxes along the platform.

**Checked against a live server** (2026-11-06: `rts_server.exe` with
Kuban, one `rts1.exe` driving an ED9M, the observer as openRTS):
- the login, the wait for a train, the snapshot over the network (it
  writes back byte for byte and fits Kuban whole), a reconnect under the
  same nick (the server sends the assignment again by itself);
- junctions and signals as the route assembly and its cancelling set them:
  the exit signal white on a route given by hand, green on one from the
  assembler, as in RTS;
- the ED9M moving, smooth since the curve and the clock.

**The look of remote trains** (as RTS draws another player's train: its
own light conditions and pantograph rules are not worked out, `0x4F07D4`):
- when a train comes on the track the observer asks its owner for its
  whole look, `state_request` 2 (as `rts1.exe`, `0x4D0228`);
- `car_light` switches a light of the car's `Lights`, by its index;
- `car_state` gives the raised pantographs and, for a diesel, whether its
  engine runs (`TrainView::set_remote_light` / `set_remote_look`).

**The observer's place:** it sends the camera's tile and position as
`player_pos` four times a second while the camera moves and every 5 s
anyway, as `rts1.exe` does. The player's place is the camera's, not the
train's. The server relays a train's lights, look and sounds only to
players within 3 km of it, and the dispatcher's map shows the person; its
players table's "Отклик" (seconds since the server last heard the player)
no longer grows. A remote train the camera comes back to, within 2.9 km
after being beyond 3 km, is asked for its whole look again
(`state_request` 2, as `rts1.exe` when it loads the train again): the
lights and looks it changed meanwhile never came.

**Own trains** (stage 2, step 2): the trains the dispatcher assigned are
simulated here, one of them driven with its DLLs, cab and keyboard, and the
others see them:
- **Several trains can be ours.** The first in the snapshot is placed as the
  driven train (`TrainView::place_driven`), the other ones after it as
  trains standing here (`TrainView::add_local`), then the remote trains. On
  foot, another own train is got into as the driven one: at an exterior door
  of its cab the same prompt shows, and Enter makes it the driven train
  (`TrainView::board`), then opens the door or climbs the steps as at any
  cab of his; the Train panel lists them with "Drive" as a reserve. Own
  trains placed while the player's DLLs run join their host, as a part cut
  off does: a DLL is bound when the player first gets in and goes on after
  he leaves. In a network game Track control is the player's map, a view
  only (2026-11-30): the trains, junctions and signals as they are, the
  signal info window, "Teleport here" (the menu and Ctrl+T); nothing is
  thrown, set, placed or changed there, the server and its dispatchers own
  the track. Nor are the Train panel's paths, consists and situations. Each own train sends its position, look and sound by
  itself. Its DLLs start in the snapshot's state: "Холодный" 0 (cold, the
  handbrake on), "Включен" 1, "Движется" running, as `rts1.exe` (`0x5026FC`
  reads the train byte `+2`). The server changes the state by itself: a
  train left "Движется" comes back running.
- **Its position** (`train_pos`, from the rear end as the snapshot gives
  it, `net::position_of`): at once when it starts, every 1.5 s while it
  moves, and a last one with `train_stands` when it stops, also once when
  it is placed. A train that stands sends speed 0 exactly: the server keeps
  the last speed, and the ТЧД console holds a PLAYER train with any other
  as "Движется", its state and player locked (`reverse/dispatcher.md`).
  The server keeps the position: the next login puts the train where it
  stopped.
- **Its look:** a light's `car_light` when it switches; `car_state` (the
  raised pantographs, "running") at most every 250 ms when it changed. A
  client that loads the train asks with `state_request` 2; the answer is
  the lit lights (every light starts off there; `rts1.exe` sends all of
  them, 275 a car on an ED9M) and every car's `car_state`.
- **Its sound:** every discrete trigger of the exterior `.sms`
  (`sound_trigger`, slot 3), except the group's
  `NonDistributableTriggers`; Var1..Var8 and the distance travelled
  (`sound_values`) at most every 200 ms when they changed. The volume is
  sent as 1: it is the DLL's `SMSObject` volume (`+308`), which the DLL host
  does not read yet.
- `player_pos` carries the driven train's id (0 on foot) in its second
  field, as `rts1.exe`; the first stays 0; `train_pos` for
  an own train is ignored (`rts1.exe` keeps its own trains' position),
  `train_pos_forced` puts it there.
- **Taken off the track** (`train_remove` 0, the console's "Удалить из
  мира"): the train leaves the track here and stays ours; if the player
  drove it, he is let out where he was (`TrainView::drop`: no train, the free
  camera). The server puts it back with its position and `train_stands`
  (`rts1.exe` takes `0x4603` for a train out of play, then `0x4606` puts it
  in play, `0x4C3DE0`); the player takes it again when he has no train.
  RTS crashed its owner here (`reverse/multiplayer-protocol.md`).
- **Deleted** (`train_remove` 1): gone, the player let out as above.
- **Assigned during play** (`train_assign`): a train given to us becomes
  ours where it stands (driven when the player has no train, else
  standing); one taken away is drawn as another client's from where it
  stood.
- A train taken away leaves its sounds stopped (`TrainView` stops a removed
  train's voices at the next sound update; before, its loops played on).

**Remote sound:** `sound_trigger` and `sound_values` for slot 3 play the
car's exterior sound with the owner's triggers and variables
(`TrainView::remote_sound_trigger` / `set_remote_sound`). Its cars get the
group `rts1.exe` gives another player's train in a network game
(`docs/sound.md`, "Groups by owner"): the ED9M's head cars have only group
7 and were silent before. Its wagons play as another train's (group 5 or
0), and every car takes the groups the external camera activates. Before
2026-12-10 they took RTS's kind 0 (group 0 only), and the cars whose script
has group 5 alone were silent (testers). A TRAFFIC train the server
drives has no owner to send its sound: it is heard as a traffic train,
its engines by the seeming throttle worked out here from its acceleration
(`NetSession::move_trains`, `TrainView::set_remote_traffic`; the speeds a
console set come in `0x4508`). A client that loads a train asks its owner for
the whole sound too: `sound_state` (`0x463A`, a `0x463B` per stream) gives
each stream's current trigger, and a loop that already runs (fans, a
compressor) starts on it (`audio::SoundInstance::restore`; an inactive sound
keeps it for when it wakes, as RTS `0x4A8C00`). openRTS answers with its own
trains' streams the same way.

While a car's exterior group is off at its owner's (the engineer in the
cab), its triggers go out as they come, and its streams are not sent (not
known there, as with the sound off). Until 2026-12-07 the triggers waited
for the group's next activation and the streams went as all silent: another
player heard the ЧМЭ2's diesel stop within 5 s of starting, and its prelube
and start when the engineer stepped out (testers).

**Couplings and cuts** (`0x460F`, `0x460E`, `0x4610`):
- **Another client's:** the records follow (`net::coupled_cars`,
  `net::cut_cars`) and the trains come back with their next positions, the
  car count matching. Ends: 0 the rear, 1 the front; A's rear to B's front
  makes A's cars then B's in order (both live couplings); side 0 of a cut:
  the part is the cars from the cut on (the live cut).
- **Ours:** the driven train takes another client's or the server's train
  in as RTS does (its own train always survives; two remote trains never
  meet, `simulation::resolve_contacts`'s passive trains) and sends
  `0x460F`; a cut sends `0x460E` with a local id from 100 000, and the part
  waits, sending nothing, until `0x4610` names it (rts1.exe's flag `0x800`).
- **Taken away** (`train_assign` "not ours", also before a coupling into
  another player's train): the train stays here as another client's, its
  DLLs bound but not run (the DLL host skips trains of kind 2 and 4, as
  `rts1.exe` `0x424488`), and it goes on where it stopped when given back
  (`TrainView::give_away` / `take_back`). Own trains placed before the
  player had a DLL host join it when he gets one.
- **A DLL stays with its car**, as RTS binds it once per car (`0x5026FC`):
  every car of a network record has a key of openRTS's own
  (`net::TrainCar::key`, never on the wire) that couplings and cuts carry
  along. A car of ours that goes into another client's train leaves the
  DLL host, which keeps it parked by its key with its DLL's state; when it
  comes back (that train cut and the part given to us, or the whole train)
  its DLL goes on as it left it, without a new `Init`.
- **Two players' trains (the handover, 2026-11-30, openRTS's own).** When
  both players and the server have it (hello feature 16), the one whose
  train is taken in keeps playing it:
  - before the server tells B the train is no longer his, it asks him for
    its cars (`0x45E4 openrts_handover_ask`, why 1). B's openRTS sends their
    state as its simulation has it (`TrainView::own_state`: the cars' air,
    brakes, modules, every DLL's saved state as RTS keeps it in a saved
    game) with the cars' uids, zlib-packed in parts (`0x45E3
    openrts_handover`), and the car he drove from;
  - the server passes it to A; A's openRTS lays it over its own state of
    those cars, found by uid (`merge_handover`: their motion stays A's), so
    B's engine goes on as it was, not from a fresh `Init`;
  - the server then makes B A's helper, seated in the cab he drove from
    (`TrainView::help` with that car): his hands work that engine's DLL on
    A's computer, which simulates the whole train (B's engine's own
    traction, its 367 set as he sets it);
  - a later cut whose part holds B's cab gives that part back to him: A
    hands its cars over the same way (why 2), A's part is taken away, B
    helps no more and the part is his to drive. Since 2026-12-07 the other
    way round too (testers' double traction): when the part cut off holds
    A's own cab (`cab_car` of A's motion) and the cars left B's, those go
    back to B and the part stays A's. A part given back with its coupler
    held open (cut by "Расцепить" on it) closes it once nothing stands at
    that end within 2 m (`TrainView::watch_open_ends`). The cars handed
    back carry their DLLs' states also when A's computer ran them as a
    part cut off its host train (saved at the cut; until 2026-12-07 they
    went without: the 2ТЭ116 came back with zeros on its instruments and
    "РУЧНОЙ ТОРМОЗ 100%"), and the train given back offers no states kept
    from before ("Сохранённое состояние поезда": its state is the one just
    handed over). Its place: the server sends both parts' (`0x4603`) before
    it gives the train back;
  - the cars' air goes with them through a coupling and a cut: each
    distributor keeps its control chamber and its state
    (`RealisticAir::join`, `cut`, `reverse`). Until 2026-12-07 a new car
    count reset all of them to the pipe of that moment, and a double
    traction coupled while the pipe stood low at the joint gave no service
    braking on either engine;
  - without it on either side, B loses the train as in RTS. Checked
    2026-11-30 on one computer (server and two players on TestRoute_RTS):
    a ЧС2 backed into another, then two `mdd VL80s-001`: B's two sections
    with their 2 DLL states went into A's train (1 KB), B sat in his front
    section's cab, the server's cut gave them back with A's state.

- **A train pushing another player's (the pusher, 2026-12-07,
  openRTS's own).** Each computer moves only its own trains; another's is
  shown where its owner says. Until then a pusher ran into a standing
  train as into a wall of the same mass and the standing one, its owner
  knowing nothing of it, stayed where it was ("как будто стоит на
  тормозах"); the other player saw the pusher apart from his train.
  Now `simulation::resolve_contacts` with the other's train passive
  stops ours at its buffers as at a wall and tells the force it puts in
  (`ContactResult::push`, from the speed taken off ours, at most its
  mass times 3 m/s²). The pusher's openRTS sends it 10 times a second
  (`0x45DD openrts_push`: u32 the pushed train, u32 the uid of its end car
  pushed at, f32 the force in N over that time); the server sends it on to
  the train's owner, or puts it on a train it runs itself (its own trains
  do not meet players' trains in its step yet: those meet them on the
  player's computer). The owner's simulation
  puts that force on the end car for 0.3 s (`Train::set_push`; an asleep
  standing train wakes), so his train moves off by its own brakes and
  mass, and the pusher follows it at its buffers. An older openRTS on
  either side: as before. Against another's shown train only the speed
  closing in is an impact: its place already a few tenths of a metre
  into ours (a late package) is none. The server's place of a train and
  its owner's next one, a few hundredths of a second apart on two
  clocks, are joined only if the way between them fits their speeds;
  otherwise the train is put there (`RemoteMotion`; until 2026-12-07 the
  0.3 m between them was drawn at 10..15 m/s, and a part given back at
  a cut ran with it into the other's train and derailed).

**The rest of the server's world:**
- **Pause** (`0x4616`): time and trains stand; nothing is sent, as RTS.
- **Speed posts** by the train's category from the server ("Прочий" obeys
  every post, `docs/paths.md`); in single player by the cars as before.
- **The line:** the snapshot's and play's `0x4646` (a substation off, its
  voltage), `0x4648` (phases), `0x4647` (a section's source: its own, one,
  "отключено") and `0x4645` (a piece's own supply) go into
  `simulation::Electrification`; our electric trains' draw goes to the
  dispatchers every 2 s window as `0x4649` (substation, phase, energy,
  seconds; 14 bytes as `rts1.exe` sends them).
- **Track retarders:** the snapshot's and play's `0x464B` (a retarder's
  point: its `.objectindex` ref ID, the point, the setting in percent) set
  `simulation::Retarders`; a dispatcher's console sends its own as RTS's
  does (`track.md`, "Track retarders").

**Checked against a live server** (2026-11-06, the ChS4z "1337" driven in
openRTS, an ED9M in `rts1.exe`): the ChS4z moves, stops, raises its
pantographs and lights up the same in both; the ED9M's horn, whistle,
traction, brake shoes and couplers sound in openRTS.

**Checked offline** with a fake server replaying the saved snapshot: a
train taken away and frozen, another client's coupling it in (9 cars) and
cutting it off again (a train of its own), and the part given back to us:
its car came back with its DLL.

**Checked against `openrts-server`** (2026-11-15, it keeps the rules of
`rts_server.exe` that matter here: a position with another car count is
dropped, the speed alone kept):
- **Our coupling with another client's or the server's train was never
  sent until 2026-11-15.** The remote train taken in leaves the track here,
  and `move_trains`, which ran first, forgot its id; `send_couplings` then
  could not name it. The server and its consoles (the ТЧД map) kept the two
  trains and dropped every position of ours with the cars taken in: the
  train stood where it had coupled, its speed going on in the console's
  list (testers: a steam engine "standing at its start" while it ran far
  away; "coupled at ours, not on the console"; giving the cars to the
  player first worked, our two trains coupling being named from our own
  list). Now the couplings go first in the frame. Checked: the VL80s-606
  coupled to 11 standing coaches, the server's train 13 cars, no position
  dropped; a cut (part 3 named by `0x4610`).
- **The server's own coupling into our train** (a LOOSE train run into
  ours, `rts_server.exe` `0x40DCDC` → `0x4501E0`: `0x460F` to everyone,
  the owner too) and **a cut of our train by someone else** (`0x460E`
  naming it) were left; the same car count trouble. Now our train takes the
  cars in (`TrainView::join_trains`, not sent back) or is cut the same way
  (`TrainView::cut_train`), the part ours under the server's id. Checked
  with the server's `couple` and `cut`.
- A position the server drops for its car count is logged by
  `openrts-server` once per train (`train N: a position with M cars …:
  dropped`); `rts_server.exe` says nothing.

**Derailments** (2026-11-07, as `rts1.exe` in the live capture):
- **Sent.** When a car of an own train comes off, and with each `0x4603`
  while the train still moves, `0x4636` goes to the server: a `u8` per car,
  then a `0x4638` per derailed car (`net::encode_derail`, the capture's
  layout byte for byte; the meanings PROBABLE): its heading, its place in
  the tile, its roll now and at rest, m·g, a state 0 as it comes off and 4
  once it rolls. Every client lets the cars fall itself from it; the server
  marks them.
- **The train stays one.** RTS damages the coupler between an overturned
  car and a neighbour that stays up (`0x581694`, flags 16/32); openRTS cut
  the train there until 2026-11-07, and its coupler-force check cut it
  between derailed cars too (an ED9M fell apart in three on a curve, three
  trains on the console). Now neither cuts.
- **Back on the rails** only by the dispatcher, as RTS: "Удалить из мира"
  and placing it again. C does nothing in a network game (it put the
  driven train at the camera, which the others never saw).
- **Not yet:** another client's `0x4636` is read and left: its cars show on
  the rails.

**Not yet:** a piece of track's `0x4645` `u8` is read and left (PROBABLE:
kept for the server's list); the console's dispatcher packages (stage 3 and
5).

## Players and helpers (openRTS's own, 2026-11-15)

Between openRTS's server and openRTS players; `rts1.exe` and
`rts_server.exe` never see these packages. Since 2026-11-30 a newer
openRTS is a train's owner instead of a helper (`docs/train-owners.md`).

**A train the server runs** (2026-11-30, car-architecture.md step 5 part
6): the server is its engineer (user 0, the nick «сервер»). A player
given it gets `helper` "helping" for it, not `train_assign`; his openRTS,
waiting for a train of its own, asks for the world on that note. The
server sends him its cab (`helper_cab`) for the car he watches, takes his
hand (`helper_input`), and sends everyone its motion (`0x45EE`,
`train_pos`), sounds (`sound_trigger`, `sound_values`), cars' views
(`openrts_car_view`) and its helpers their F5 (`openrts_helper_cars`), as
an owner's openRTS does.

- **Hello** (`0x45F4 openrts_hello`, `u16` features, 1: players and
  helpers; then, since 2026-11-16, `u8` 1 when the game is a thunderstorm,
  the server's answer: its login said rain, docs/weather.md; a reader of
  the features alone stops before it; since 2026-11-21 then, when the
  server lets its game be joined from Discord, `u8` 1, the address for
  the others, `text_u16`, empty: the one each player connected to, `u16`
  the players connected and `u16` its places, 0: no limit; the server
  sends this answer again whenever the players' number changes; since
  0.66.0 then, when the server's route is built from an openRTS project,
  `u8` 1 and its build hash, 4 `u32` low word first, the Discord part's
  `u8` 0 before it when there is none: a player whose route is another
  build is told so in the chat, docs/editor.md 2.4). The client sends it right after its login. `rts_server.exe`
  leaves an id it does not know to its main thread
  (`reverse/multiplayer.md`, "Routing"). openRTS's server answers it, and
  only then does the client send the packages below. An openRTS player on
  an openRTS server does not wait in the menu for a train: it asks for the
  world at once and looks round with the free camera. The dispatcher can
  give it a train any time, and another player can take it as his helper.
- **Joining from Discord** (2026-11-21, discord-rpc's way over the same
  local pipe as the profile's line, `platform/discord_presence`). When the
  server allows it (its window's "Вход через Discord", `--discord-join`),
  a player's profile carries a party (`openrts-<hash of the address>`,
  the server's count of its players of its places; without a limit no
  count) and the join secret `openrts1 <host:port>`:
  the server's address for the others, else the one he connected to (not
  127.x). Discord then shows the others "Ask to Join" / "Join"; the game's
  own buttons go meanwhile (Discord takes none with a secret), and the
  game answers "Ask to Join" yes (`SEND_ACTIVITY_JOIN_INVITE`). The one who
  joins needs openRTS's start menu started once: it writes Discord's
  `discord-<application id>` scheme under `HKCU\Software\Classes` to start
  `openrts_game.exe`, which Discord starts (or finds open) and hands the
  secret (`ACTIVITY_JOIN`). The menu puts the address in "Сетевая игра" as a
  driver and connects when the nick and the RTS folder are there. The
  address goes to whoever joins, as the server's own players have it; the
  port must be reachable as for any player. Checked 2026-11-21: Discord
  took the activity with the party and the secret (no error); the
  buttons at another account and a join wait for a try by two people.
- **Players.** The other players' places come as RTS relays them
  (`0x462D`: the sender's id, its place, its name). openRTS showed nothing
  of them until now. Now it shows:
  - their names over the world where their cameras are, with the distance
    (the panel's "Имена игроков над миром", on by default);
  - the panel's "Игроки": each player, his train or "on foot or the free
    camera", how far.
- **Helpers** (помощник машиниста; RTS: `0x461F` and a peer link,
  `reverse/multiplayer.md`, "Helpers"). Here everything goes over the
  normal connection, and the server forwards it by train, so nobody needs
  an open port:
  - `0x45F5 helper` (`net::HelperNote`: kind, train, user, value, nick). A
    player asks to help on a train ("Попроситься помощником" next to a
    driving player in the panel). The engineer gets a window ("X просится к
    вам помощником": "Принять" / "Отказать"). The server tells both sides
    the outcome: waiting, helping, refused, not possible, ended. The
    engineer can let a helper go, and the helper can stop.
  - `0x45F6 helper_cab`, engineer → server → his helpers. It carries the
    cab of the car the helper is in, as the engineer's DLLs show it: the
    DLL host's `CarOutput`, zlib-packed (about 370 bytes for a ВЛ80Т cab
    of 150 switches, 200 displays and 2 screens). The cab triggers posted
    since the last stream go with it; the exterior sounds, lights and
    doors do not, since the train's own packages carry those to everyone.
    It goes ten times a second while the cab changes and every second
    anyway.
  - `0x45F7 helper_input`, helper → server → engineer. "I am in car N"
    every second; a switch put at a state (CanSwitch / Switched, as the
    engineer's own hand); a drag of a lever (delta in states, let go).
  - `0x45E5 openrts_helper_cars` (0.53.1), engineer → server → his helpers
    on that train, twice a second while he has some: the train's cars as
    his simulation has them, for the helpers' F5 (their copy of the train
    is not simulated, its air stood at nothing). u32 train, u32 the car he
    drives from (`0xFFFFFFFF` none), u16 its УР (1/1000 atm, `0xFFFF`
    none), u16 cars and per car u8 pipe ends, chocks, valves, handbrake
    (%); u16 pipe, auxiliary reservoir, control chamber, cylinder, the
    independent brake's cylinder, main reservoir (1/1000 atm); i16 force,
    u16 brake force, i16 the coupler behind it (100 N). The server takes it
    from the train's owner only, as `helper_cab`.
  - `0x45FD openrts_cab_doors`, whoever is in a cab → server → the others on
    the train: u32 train, u32 car, u32 n and a byte per door of its .sd (1
    open); since 0.53.1 u32 m and a byte per InteriorWindow after them (an
    older package ends before: its windows are left). Each as wanted, where
    it is going, not as its node stands: a door still opening was "shut" to
    the one it was sent to, who sent that back, and the door opened and
    shut by itself (testers 2026-11-29). Taken from another hand, a door or
    window that moves sounds.
- **The helper's side** (`TrainView::help`). The engineer's train, another
  client's, becomes the first train here; the helper's own driven train
  stands meanwhile, its DLLs waiting in the host, and is driven again when
  the help ends.
  - He stands by the chair of the engineer's cab and walks the train as in
    his own.
  - The cab draws the streamed state: switches, needles, lamps, screens,
    texture changes and the cab lamps' light. Its cab sound plays with the
    engineer's DLL variables and triggers.
  - His clicks, drags, wheel and cab keys run through the same switch
    logic as on his own train (`LegacyCab::remote`), and only the
    resulting switch states and drags go to the engineer. A switch he
    moved shows at once; the engineer's answer comes with the next stream.
- **The engineer's side.** A helper's hand is done by his DLLs as his own
  would be (`TrainView::helper_hand`). The helper's train stays his: it
  moves, brakes and sounds by his packages, as any other client's.
- **Not yet:** helpers with `rts1.exe` on either side (the relay of RTS's
  peer link, `roadmap.md`); the helper's ears hear the train's exterior
  sounds as another train's, through the cab.
- **Checked** (2026-11-15, one PC): `openrts-server` on TestRoute_RTS, a
  ВЛ80Т given to EngA, HelpB walked in without a train and asked to help;
  EngA took him. HelpB sat in the cab, which came in 373 bytes. HelpB's
  hand put switch 34 at 1: EngA's DLL took it ("done"), and the next
  stream showed it at 1 at HelpB's. When HelpB left, EngA was told.
  Test hooks for such runs: `OPENRTS_MP_HELP=<nick>` asks him,
  `OPENRTS_MP_TAKE_HELPERS` takes every helper, `OPENRTS_MP_HELP_SWITCH=
  <id>:<state>` works that switch once the cab is here.

## Cargo (openRTS's body of `0x461C`, 2026-11-26)

A car loaded at a pickup (`cargo.md`) sends `0x461C car_cargo`, as RTS
does, with openRTS's body (`net::OpenrtsCarCargo`): `u32` the server's
train, `u32` the car (the server reads these two, keeps each car's last
and gives them to those who join with the snapshot), `u8 'o'`, `u8` 1,
`u32 n` and n loads: `u16` the cargo kind's code, `text_u16` the cargo
object's id, `i32` area, `f32` volume m³, `f32` mass kg, `i32` count,
three `f32` its place and three its size. All the car's loads, replacing
what it had; at most twice a second per car while one pours. A body that
is not openRTS's (RTS's own) is left alone. A train placed later (another
player's not yet on the screen) gets the bodies kept with its record.

## Fast positions (openRTS's own, 2026-11-26)

RTS sends a moving train's position every 1.5 s, so the others draw it
1.75 s behind: at 60 km/h 30 m from where it is. openRTS's server, with
its setting "Fast train positions" on (by default; `--no-fast-positions`,
the console's `fastpos on|off` at any time), says so in its hello's
answer (feature `2`, `net::openrts_feature_fast_positions`). Its openRTS
players then send each own train's motion 10 times a second while it
moves, and once when it stops:

- `0x45EE openrts_train_motion` (`net::OpenrtsMotion`, 25 bytes): `u32`
  train, `u32` the sender's clock in ms (wrapping), `u32` TDB vector node,
  `f32` offset, `u8` direction (the rear end, as `0x4603`), `f32` speed,
  `f32` acceleration. The clock is the steps' own (`TrainView::step_time`,
  steps × 0.05 s): the samples lie exactly as far apart as the steps that
  moved the train. A frame's clock drifted from the steps by ±3 %, and the
  train drawn at a steady 12 m/s went 11.6..12.4.
- The server relays it to its other openRTS players, for a PLAYER train it
  knows; switched off, it drops it and tells the players at once (the hello
  again).
- `0x4603` still goes every 1.5 s: the server keeps the train's place and
  cars by it, and a player without fast positions draws by it.

The receiver (`NetSession`, `net::RemoteMotion::add_timed`) puts the
sender's clock on its own:
- `least`: its own time minus the sender's at the earliest arrival seen,
  let rise 0.1 ms a second for the clocks' drift;
- the samples' times: the sender's plus a `base` eased towards `least` at
  2 ms a second, so their spacing stays the sender's (a jump of a frame's
  33 ms waved a steady speed by 2 %);
- the delay drawn behind: 0.15 s (a package interval, up to a third more
  at the sender's frame rate), how late they came lately (up at once,
  halved in some 14 s), 0.03 s for the frames: about 0.2 s on a LAN;
- the drawing clock eases towards it at most 2 % off, its pace changing
  over half a second;
- past the last sample the train runs on half a second at most, at its
  acceleration, never turning back;
- while they come (2 s), the train's RTS positions only keep its record.
  Switching between the two (the setting changed, or a train set off
  after standing) keeps the samples and eases the clock 10 % faster or
  slower to the new delay (1.55 s: some 15 s) instead of jumping.

Checked 2026-11-26 with the server and two players on one computer
(30 frames a second, a railcar sped up to 12 m/s and stopped): drawn 0.18
to 0.25 s behind instead of 1.75 to 2.6 s, every frame's way within 0.07
m/s of the speed drawn, no frame back. The hooks for such runs:
`OPENRTS_NET_DRIVE=<m/s>:<from s>:<to s>` speeds the player's first train
up at 0.5 m/s² and stops it at 1 m/s²; `OPENRTS_NET_TRACE=1` prints each
remote train's way, speed and delay each frame and each motion sent;
`OPENRTS_CONTACT_TRACE=1` (2026-12-07) prints both trains of a collision:
own or another's, their ends' places, their cars' speeds, the gaps at their
ends and the force.

Since the same day an RTS position after the train stood measures no
interval (a train that stood a minute is not sent every minute: the delay
grew to 2.6 s, 3 s at most).

## Positions by UDP (experimental, 2026-11-28)

The fast positions (`0x45EE`) may go by UDP instead of TCP: TCP holds back
every package behind a lost one until it is sent again (100 to 300 ms),
UDP lets the next position through. The server's setting "Positions by UDP
(experimental)" (off by default; `--udp-positions`, the console's `udppos
on|off`) with the fast positions on:

- the server listens for UDP on its TCP port's number (open both in the
  router or firewall);
- after an openRTS player's hello it sends `0x45EB openrts_udp_offer`: a
  random token (u64) and the port (u16);
- the player sends a hello datagram with it once a second, the server
  answers each from the address it came from (so a player behind NAT is
  reached);
- a datagram: `oRU1`, a kind (1 hello, 2 answer, 3 package), the token
  (u64), then a package's frame as on TCP; at most 1200 bytes;
  `include/openrts/net/datagram.hpp`;
- while answers come (3 s) the player sends its motion by UDP and the
  server sends it the others' by UDP; silent for 3 s, both by TCP again,
  with no step of their own; the server takes only `0x45EE` by UDP;
- by UDP a player sends its motion 20 times a second (each physics step,
  0.05 s), by TCP 10; the others measure the interval and draw the train
  one and a half of it behind, plus how late they come;
- a motion older than the last one taken (UDP may reorder them) goes to
  its place among the samples, the same one again is dropped (as the
  snapshot buffer of the user's Unreal simulator, kept by tick).

Everything else stays on TCP. Checked 2026-11-28 with the server and two
players on one computer: both on UDP, 20 motions a second, the other's
train drawn 0.14 to 0.22 s behind (median 0.20; by TCP 0.18 to 0.26,
median 0.24). No loss on one computer: the main gain is where packages
are lost. `openrts.net_world` puts shuffled and repeated motions in order. The test `openrts.server` runs the offer, the hello,
a package each way and the way back to TCP on the loopback.

## Car views (openRTS's own, 2026-11-29)

RTS sends a train's lights by `car_light`, one light at a time, and only
its changes; a player loading the train gets the lit ones. Its sounds go by
their triggers. A change missed — the player beyond the 3 km audience then,
reconnected, or the train re-laid — stays: a light out on the owner's train
lit for ever, a horn whose release was missed sounding for ever, different
for each player (testers 2026-11-28; "since RTS").

- **`openrts_car_view` (`0x45E8`)**: a car as its owner shows it, whole. The
  layout is u32 train, u32 car and u8 flags, where bit 0 means the periodic
  whole. Then come u16 lights with a bit each (light k in byte k/8, bit k%8:
  on), then u16 streams with a u16 each: the exterior sound's streams, the
  trigger whose loop plays + 1, 0 silent; none while the owner's exterior
  group is off (his camera in the cab). Since 0.53.1 then u8 the car's
  brake pipe ends (`pipe_hose_*`, `pipe_cock_*`, the cables' bits): a train
  taken in by a coupling is made anew on the other computers with every
  inner joint joined, so its hoses showed joined there while the owner's
  hung and no air went (testers 2026-11-29). A wagon without lights or
  sound sends its view for them too. Later fields may follow.
  - Sent on a change, at most 4 times a second, and whole every 5 s, every
    car, and at once when another player asks for the train's look
    (`state_request` 2).
  - A destination board of sprites, hundreds of lights, is one package a car.
- **The hello's feature 4** (`net::openrts_feature_car_view`). A player
  sends it: it takes the package. The server's answer has it: it relays the
  package.
  - The server relays a view, like `car_light`, to the players within 3 km,
    but only to those with the feature.
  - When both the sender and the player have it, the server sends that
    player no `car_light`: he has every light from the views. An older
    openRTS still gets `car_light`.
- **The receiver** sets every light of the car, the ones out too. On a whole,
  it sets a sound stream as the owner's only where the owner's stream stood
  the same as in the whole before (5 s) and differs here. A change on its way
  — the horn just blown, its trigger still to come — is not cut;
  `SoundInstance::sync` stops a stream the owner has silent (`restore`
  leaves those). The streams are compared only when both sides have as many,
  the same group.
- **A train given to another player** draws its lights and plays its sound
  only from what the new owner sends, not from its stopped DLLs.

## Head and way (openRTS's own, 2026-11-29)

A train's **head** and its **way** are two things.

- **The head** is the end it is driven from. Only the client knows it; the
  server sees cars.
  - `0x45EE` carries the driver's cab end (the trailing u8, since
    2026-11-28) and, since 2026-11-29, a trailing u16: the car he drives
    from, 0-based, 0xFFFF unknown.
  - The dispatcher may set the head himself, at the first or the last car's
    end (RTS's ТЧД "Голова сзади", a console-only flag there). The setting
    wins over the cab until set back to "by the cab".
  - "First" and "last" name the ends of the car list, which says nothing of
    the track: a coupling or a cut drops what the dispatcher set, and the
    cab car until it is told again.
- **The way.** Moving, it goes head first or backs, away from its head.
  Standing, it goes head first next unless the dispatcher set it to back;
  that setting goes once it moves.
- **The routes.** Moving, they are laid the way it runs. Standing, from its
  head, or from the other end when set to back. With no head known, the way
  it last moved.
- **`openrts_console_heads` (`0x45E7`)**, server → consoles with each
  `console_state`: u32 count, then per train u32 train, u8 head (0 unknown,
  1 its first car's end, 2 its last car's), u8 flags (1 set by the
  dispatcher), u16 cab car, u8 the way set (0 none, 1 head first, 2
  backing) and u8 motion (0 stands, 1 head first, 2 backing, 3 moving with
  its head unknown). Consoles before it leave it. The commands are the
  console's `head` and `way` (docs/server.md). Since 2026-12-09 a section
  follows for the TRAFFIC trains: u32 count, then per train u32 train, u8
  flags (1 going, 2 couples, 4 driven by the server, 8 its own speeds),
  f32 top speed (m/s), f32 acceleration and f32 deceleration (m/s²).
  Readers before it stop after the heads.
- **`openrts_console_waiting` (`0x45E6`)**, server → consoles with each
  `console_state`: the routes by signals waiting for their junctions. It is
  u32 count, then per route u32 train, text_u32 why (the server's words),
  u32 seconds waited, u32 spans and per span u32 node, u8 forward, f64
  from, f64 to. The spans are its way as last planned, drawn orange on the
  map. An empty list clears them.
- **`openrts_console_releasing` (`0x45E2`)**, server → consoles with each
  `console_state` (2026-12-03): the routes given up while their train
  approached them, their junctions still held (approach locking,
  `docs/server.md`). The layout of `openrts_console_waiting`: per route
  u32 train, text_u32 the junctions held ("12, 14"), u32 seconds left, the
  spans of the stretch still held (from the train's rear to past its last
  junction held), drawn red on the map. An empty list clears them;
  consoles before it leave the package.
- **Routes without a train (2026-12-03, `docs/server.md`).** The server's
  hello has feature 64 (`openrts_feature_free_routes`); a console offers
  them only then: an older server takes the longer ask below as broken and
  answers nothing.
  - `console_route` (`0x45ED`): flag 16, then after the branches u32
    node, f64 offset and u8 forward: the start signal's place, facing the
    way it protects; the train is 0. Preview and set as a train's route
    (fetch: nothing to edit).
  - **`openrts_console_free_routes` (`0x45E1`)**, server → consoles with
    each `console_state`: u32 count, then per route u32 number (the
    console's `route free <n> cancel`), text_u32 its label, u32 the train
    that took it (0 none yet), u8 kind (0 train, 1 shunting, 2 by the
    invitation signal), u32 spans and per span u32 node, u8 forward, f64
    from, f64 to: the stretch still held (from its train's trailing end).
    An empty list clears them.
- **`openrts_console_segment_waits` (`0x45E0`, 2026-12-05)**, server →
  consoles with each `console_state`: why the queue's segments wait, those
  that do (`docs/server.md`, "Why it waits"). u32 count, then per segment
  u32 its id, u8 kind (1 its turn has not come, 2 the segment before holds
  it, 3 something is in its way), text_u32 why (the server's words, the
  seconds left in them). An empty list: none waits; consoles before it
  leave the package.
- **`openrts_console_approach` (`0x45DC`, 2026-12-10)**, server →
  consoles: a train took one of the two block sections before a station's
  home signal, the dispatcher's approach bell (`docs/server.md`, "The
  approach bell"). u32 train, u32 its number, u8 section (1 the one ending
  at the home signal, 2 the one before it, ending at the signal in front of
  the home signal), text_u32 the home signal's name, text_u32 its station
  (either may be empty), u32 the TDB item of its first head (where the
  console's map goes from its notice). Consoles before it leave the
  package.

## Chat and voice (openRTS's own, 2026-12-06)

The openRTS players and dispatchers write to each other and talk over
the "train radio" through an openRTS server (`include/openrts/net/voice.hpp`;
the window: `viewer/src/chat_window.cpp`; the sound:
`include/openrts/audio/voice.hpp`). A player says it has them in its hello
(`openrts_feature_chat` 128, `openrts_feature_voice` 256); the server's
answer has the chat always and the voice while it relays it (its setting
"Voice between players and dispatchers", `--no-voice`, the console's
`voice on|off`); a dispatcher's console takes both from any openRTS server.

- **`openrts_chat` (`0x45DF`)**, both ways: u8 kind (0 to everyone, 1 to
  one player, 2 the server's own word), u8 flags (bit 0: from a dispatcher),
  text_u16 the sender's nick (the server puts it on), text_u16 the
  addressee (personal), text_u16 the text (at most 400 units). The server
  trims it, drops lines beyond 8 a player in 10 s, sends a personal one to
  its addressee and its sender (no such player: a server line back), every
  other to all who take the chat, and keeps the last 30 to everyone for
  those who come later. Its log has the lines to everyone, a personal one
  without its text. Its console's `chat <text>` is the server's own line.
- **`openrts_voice` (`0x45DE`)**, both ways: one 20 ms Opus frame of a
  talk (48 kHz mono, 24 kbit/s, Opus's in-band correction on): u32 the
  speaker (the server's user id; 0 from a player), u16 its number in the
  talk (from 0), u8 flags (bit 0 the talk ends, bit 1 a dispatcher, bit 2
  aloud, not on the radio, bit 3 heard directly: the place follows),
  text_u16 the speaker's nick, u8 gain and u8 signal (0..255 for 0..1, the
  server's for this listener), u32 the speaker's distance from this
  listener in metres (the server's, between two players' places;
  `0xFFFFFFFF` none: a dispatcher), with bit 3 the speaker's place (i16
  tile x, i16 tile z, f32 x, y, z as his `player_pos`), u16 length and the
  Opus bytes (none with the end alone). By UDP while the player's datagrams
  get through ("Positions by UDP"; the server takes `0x45DE` by UDP too),
  else TCP. What a player sends of the distance and the place is not
  taken: the server puts its own on.

The server decides who hears a talk and how loud, the listener mixes:

- two players by the distance between their places (`player_pos`, the
  camera's): the gain falls from 1 at the speaker's place to 0.2 at 10 km
  (straight), the signal from 1 to 0; beyond 10 km, or a place not known,
  nothing (the user's figures, 2026-12-06: no open standard for the
  locomotive-to-locomotive reach of the train radio was found);
- a dispatcher is heard everywhere at 0.7 and hears everyone so (one
  dispatcher for now: the user's 60..80 %);
- at most 5 talks a listener at once (`voice_channels`): a new one beyond
  them is not sent him; one that ended or went quiet for 0.5 s frees its
  place; at most 60 frames a second a speaker;
- a player gone out of reach while another talks gets the talk's end;
- heard directly, not by radio (2026-12-06, the user's: the helper does
  not hear his own engineer through the radio): a player within 15 m of
  one talking on the radio (`voice_near`: the same cab or section) gets
  his voice at full gain with his place; a talk **aloud** (a key of its
  own) reaches only the players within 50 m (`voice_aloud_reach`), with
  the place, no one farther and no dispatcher (a dispatcher's "aloud" goes
  by radio: he is nowhere in the world).

On the listener's side (`ChatWindow`) each talk is a stream in the mixer
(`AudioEngine::open_stream`): it waits for 60 ms of it before it plays and
again whenever it runs dry, lost frames (UDP) are made up from the next
one's correction data or by Opus's concealment, and the voice comes as the
train radio gives it (`audio::RadioVoice`, the setting "As the train radio",
on by default): first down to 8 kHz and back (a low pass at 4 kHz, every
sixth sample, straight lines back up, the low pass again: what lies above
4 kHz folds back below it, the narrow line's grit; as the user's earlier
TeamSpeak radio did it), then the band 300..3000 Hz, a limiter, a hiss from barely there
near to plain at the reach, short drop-outs near the reach, and the
squelch's burst when the talk ends. A voice heard directly is not the
radio's: its full band, as loud as the radio's near (the same gain and
limiter, `audio::plain_voice`; so is a radio talk with the radio's sound
off), panned by its side from the speaker's place in the scene
(`AudioEngine::set_stream_place`). Its loudness goes by the frame's
distance, the server's between the two players' places (full within 15 m,
down to 30 % at 50 m, `net::direct_voice_gain`), not by the listener's own
camera against the speaker's place: that place lags a moving train by up
to a quarter of a second and the way here, metres at speed, and with
2 / distance from 2 m (as it was until 2026-12-07) the helper in the same
cab was all but unheard. The others' voices have a volume of their own
(0..200 %), within the game's sound volume; since 2026-12-10 its 100 % is
twice what it was (the old 100 % is 50 %, 200 % four times it): in a loud
cab the dispatcher went unheard (testers). An old setting ("voice_volume")
is taken over as it sounded, as "radio_volume".

The radio is simplex, as a train radio: while the player holds the
radio's key, the talks heard by radio go silent (decoded on, so each goes
on where it is when the key is let go), and no squelch burst; the voices
heard directly are heard on, and talking aloud does not key the radio.
The chat window says who is talking, a line each: "Player "A" is talking,
5.68 km away, signal 43%" (from 1 km in km, nearer in m), "Player "A" is
talking aloud, 3 m away", "Player "A" is talking on the radio next to
you, 1 m away", "Dispatcher "D" is talking"; folded, the window shows
them over it too.

The talker holds the radio's key (the mouse's forward side button by
default; Backspace or the right Ctrl) or "On the radio (hold)", or to
talk aloud the aloud key (the right Ctrl by default; Backspace or the
side button) or "Aloud (hold)" (not on a dispatcher's console); both
held, the radio; from one to the other while talking ends the talk and
starts another. The voice settings' "Hear myself through the radio (a
check)" plays the microphone back at once, without the server, while the
settings are open: through Opus and the radio at a signal chosen (0..100 %,
"as from (1 - signal) * 10 km"), as loud as the server would give it
(headphones: through speakers the microphone hears itself). The microphone (the system's
default or a chosen one, its gain 0..300 %) opens at the first talk and
stays open for the game, but nothing is sent unless the key is held; the
last 60 ms before the key and 0.2 s after it go with the talk. Tab goes to
the chat's line, Enter sends it to everyone, `/л <nick> <text>` (or `/w`)
to one player. The window's cross hides the chat (remembered,
`chat_hidden`; testers could not get rid of its folded bar): then only the
last 15 s of lines and who talks show in its corner, with "Tab: the
chat" (that alone for 10 s after hiding it or after a start with it
hidden), and Tab shows the window again. Settings: `viewer_state.ini`'s
`voice_*`.

A server may record the talks (server.md, "Voice records"): its hello's
answer then has `openrts_feature_voice_recorded` (512), the chat window
says "The server records the voice.", and each one coming gets the
server's line about it in the chat (the dispatcher's console too).
The chat's lines that come while a player waits for a train (its
history, the dispatcher's word) are kept for the game's chat window; the
server sends the history once a connection.

A test hook: `OPENRTS_VOICE_TONE=1` makes a player "talk" a 440 Hz tone 2 s
in every 6 instead of its microphone on the radio (`=aloud`: aloud); the
listeners log each talk heard ("voice: … talked 2.0 s (0 frames lost), at
100%, signal 100%"; heard directly "voice: … talked aloud 2.3 s (0 frames
lost), heard directly 0 m away"), the server each talk it relayed
("voice: … talked 2.1 s, heard by 1"). Checked live 2026-12-06 on
Kuban_RTS: Alice aloud and Carol on the radio where Bob stood: Bob heard
both directly, the dispatcher Carol alone by radio, the records' table
said "aloud" and "by radio".

## Tests

- `openrts.net`: fields and strings both ways, nested packages, broken
  lengths, package names, a snapshot with every modelled package written,
  read and written again byte for byte, a stray position; the packages of
  play, the own train's (a sound trigger as `rts1.exe` sent it, read and
  written back); a connection to a fake server on the loopback (the login, its reply
  without a length, an assignment, the snapshot, the hang-up); openRTS's
  own hello and helper packages both ways, a relayed `0x462D` with its id
  and name; the chat's and the voice's packages both ways, cut and broken
  ones, the voice's levels by distance, its distance and place both ways.
- `openrts.net_world`: on a synthetic switch, distances along the track,
  junctions set the server's way, a train's front from its rear end, a
  remote train interpolated, run on, stopped and put across a jump; timed
  positions (the fast ones) drawn at the delay given, at the train's speed,
  every frame further on, run on slowing, untimed again after an RTS one.
- `openrts.content.net_multdata` (with `OPENRTS_TEST_ROOT`): `RTS/multdata`
  reads without a problem and writes back byte for byte. It is skipped when
  the file is not there. The file stays in the game folder: it holds the
  players' names.
