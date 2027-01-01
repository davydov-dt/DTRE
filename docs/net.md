# The RTS network protocol in openRTS

Stage 1 of the multiplayer plan (`roadmap.md`, "6. Multiplayer"): the RTS
protocol without a network. The packages are catalogued in
`reverse/multiplayer-protocol.md`; this is what openRTS does with them.
Who decides each piece of shared state, its weak points and the plan to
give the server the last word: `net-authority.md`.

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
  RouteID in lower case, as `rts_server.exe` does: a route a mod gives
  (docs/vfs.md, "A route as a mod") of that folder or RouteID first (since
  2026-12-11: a new version of a map in another folder with the old one's
  RouteID lost to the old one's folder of that name), else the folder of
  that name (its own spelling taken from the installation), else the
  folder whose RouteID it is (since 2026-11-23: a route folder "Suojarvi
  V2" has the RouteID `suojarvi`, and was not found), with its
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
  | `refused old <version>` | the server lets in openRTS from that version on, this one is older ("Which versions are let in" below) |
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
  them, 275 a car on an ED9M) and every car's `car_state`. The server asks
  the owner at most once in 2 s a train (2026-12-12) and sends his answer
  to all who asked within 15 s; one more asked meanwhile, it asks him once
  more 2 s on. After a coupling or a cut every player asked at once, and
  as many whole answers of a long train ran its owner over the flood
  limit: he was thrown out at the coupling.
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
- A train taken away frees its cars' definitions here (each car reads its
  own .eng / .wag anew when its train is put on again: added again,
  coupled, cut, back in play). Until 2026-12-21 they stayed for the whole
  game, some 11 KB a car, and a long game's memory grew with every train
  put on again.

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
    from before ("Сохранённые состояния этого поезда": its state is the one just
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
  the train's owner, or puts it on a train it runs itself. The trains the
  server runs (its own, TRAFFIC) meet players' trains in its step too
  (2026-12-14; until then they ran through them on the server): held at
  one as at a wall, the force they put in sent to its owner the same way,
  10 times a second; a coupling with it is the player's to ask. The
  owner's simulation
  puts that force on the end car for 0.3 s (`Train::set_push`; an asleep
  standing train wakes), so his train moves off by its own brakes and
  mass, and the pusher follows it at its buffers. An older openRTS on
  either side: as before. The server passes a push on only from a train
  of the pusher's (his own or co-owned) with an end within 100 m of the
  pushed end by its copies (2026-12-12; refused once in the journal): a
  pusher whose game drew the other train where it was not pushed it from
  afar on and on, and it flew off at its owner's at kilometres a second,
  through the trains on the line. Against another's shown train only the speed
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
  "отключено") and `0x4645` (a piece's own supply; openRTS's server sends
  it for the current by the route, `electrification.md`) go into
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
player's not yet on the screen) gets the bodies kept with its record. A
train the server makes from a consist whose cars come loaded (`cargo.md`,
"Loaded from the start") has such bodies in its record from the first.

Since 2026-12-27 a car whose loaded file has a cargo of its own (`cargo.md`,
"The loaded file's own cargo") has a tail after the loads: `u8 'f'`, `u8` 1,
`u16` its kind (0 not named), `f32` its volume m³, `f32` the mass left, kg,
`f32` its whole mass, kg, as the sender's file has it (another file's reader
takes the share). No tail: the cargo is whole, as the file has it. A program
from before reads the loads and stops: the car is loaded for it as its file
says. To its own bodies, without the tail, the server adds the one it keeps
for the car (`net::with_own_cargo`), so another's word of the loads does not
put the cargo back.

Since 2026-12-30 the last tail names the pickup the car was worked at, for the
works (`cargo.md`, "Works"): `u8 'p'`, `u8` 1, `i32` and `i32` its tile's x and
z, `u32` its UiD. A program from before does not read it.

## Car menu items (openRTS's own `0x45FE`)

A car menu item done on any train (a chock, the handbrake, a valve, a
hose, a cock, a cable) goes as `0x45FE openrts_car_action` (`u32` train,
`u32` car, `u8` coupling, `u8` front, `u32` item) and is carried out on
every openRTS computer and console. A bogie's chocks and handbrake (items
1-4 and 5-6) the server also keeps in the train's record (the car flags
`0x100` / `0x200`, its handbrake) and in its run when it runs the train,
so one who joins later, comes back or gets the train from a placement
sees them as they are (2026-12-12: chocks its owner had taken away stood
on another player's screen, and the console could not tell). A coupling's
items (the hoses, the EP cable, the end cocks, the cables, the coupler's
lock; `simulation::apply_joint_item`, the game's menu does them alike) the
server carries out on a train it runs, the end cock's test (item 18) shut
again after its 10 s and a coupling's repair (17) done after its 120 s
there too (2026-12-23: the hoses and the EP cable joined came apart again
within a second or two and the menu's labels at a coupling did not
change, as the server's car views carried its run's ends untouched).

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

Since protocol v2 revision 3 (2026-12-18, "The world and the clock" below)
the server adds its own time to every motion it sends (a trailing `u64`,
36 bytes), and a client that knows the server's clock times every train's
samples by it instead of the sender's clock and the arrivals; the rest
(the delay drawn behind, the drawing clock) is as above.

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
- the player sends a hello datagram with it twice a second (once until
  2026-12-27), the server answers each from the address it came from (so a
  player behind NAT is reached);
- the hello says whether the server's datagrams come to him (u8 1 or 0
  after the token, 2026-12-27; at once when that changes): with no way back
  the server saw his hellos and sent everything into nothing. It sends by
  UDP only to one whose last hello says 1; an older openRTS's says nothing
  and is taken as before, an older server reads no further than the token;
- a dispatcher's console (openrts-arm, the game's) is offered it too from
  the protocol's revision 6, for its voice alone: everything else of a
  console stays on TCP, and one whose TCP is stuck is not let go for it;
- a datagram: `oRU1`, a kind (1 hello, 2 answer, 3 package), the token
  (u64), then a package's frame as on TCP; at most 1200 bytes;
  `include/openrts/net/datagram.hpp`;
- while answers come (3 s) the player sends its motion by UDP and the
  server sends it the others' by UDP; silent for 3 s, both by TCP again,
  with no step of their own; the server takes only `0x45EE` and the voice
  (`0x45DE`) by UDP;
- by UDP a player sends its motion 20 times a second (each physics step,
  0.05 s), by TCP 10; the others measure the interval and draw the train
  one and a half of it behind, plus how late they come;
- a motion older than the last one taken (UDP may reorder them) goes to
  its place among the samples, the same one again is dropped (as the
  snapshot buffer of the user's Unreal simulator, kept by tick). The
  samples stay at the last 64 (some three seconds) then too: until
  2026-12-21 each late one stayed for good, so over a long game every
  train's samples grew and the trains' part of the frame with them.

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
  - The head of a standing train is the end its driver's **active cab
    faces**. The cab and its facing decide it, not the car he is in: a
    one-section engine may have a cab at each end (the client's
    `driven_from_rear`: the car turned in the train, the cab turned in its
    shape, the desk he sits at). The same rule holds for electric and diesel
    engines, multiple units and shunting consists.
  - A cab is active for the head only once he **sits at its desk**, or
    while he stands where the game put him by its chair. Walking into or
    through a cab changes no head: for example, the inner cab of a
    two-section engine. Its controls are still his as soon as he walks in,
    as RTS makes them.
  - With no active cab, the last one told stays. Since 2026-12-20 the client
    tells none (0xFF) when no cab is loaded, when he is up and has walked
    off, or when he is in another car without its desk. Before, it told
    "the front" when no cab was loaded. With no cab ever told, the way it
    last moved.
  - A cab change gives the train its head from the new cab. The head and
    the way the dispatcher set go. The consoles get one line, «у поезда N
    сменилась голова: машинист перешёл в другую кабину» (a `console_reply`,
    also in the server's journal), once per change. Its physical place
    stays. The routes already laid keep their own way; only new routes
    start from the new head.
  - The client tells its cab again at a stand when the cab car or the
    train's cars change, not only when the cab's facing changes. After a
    coupling or a cut the server had no cab car until the train moved.
  - The trains the server runs keep the cab of the engine their DLLs are
    driven from at every step, standing too. Its facing is the car's turn in
    the train and its cab's turn in its shape (CabinParam 1), as a player's
    openRTS tells it.
  - The dispatcher may set the head himself, at the first or the last car's
    end (RTS's ТЧД "Голова сзади", a console-only flag there). The setting
    wins over the cab until set back to "by the cab", or until the driver
    changes cabs (since 2026-12-20).
  - "First" and "last" name the ends of the car list, which says nothing of
    the track: a coupling or a cut drops what the dispatcher set, and the
    cab car until it is told again.
- **The way.** Moving, it goes head first or backs, away from its head.
  Standing, it goes head first next unless the dispatcher set it to back;
  that setting goes once it moves.
- **The routes.** Moving, they are laid the way it runs. Standing, from its
  head, or from the other end when set to back. With no head known, the way
  it last moved.
- **On the maps** (the console's and the server window's, since
  2026-12-20):
  - the arrow is at the end the train goes towards while it moves. The
    console takes that from the train's speed as it comes, along its car
    list, not from the server's last position;
  - standing, the arrow is at the end the server says: its head and way;
  - for the train driven on that client, standing, the arrow is at the end
    its active cab faces, and with no active cab, as it last faced;
  - the label, the train's name and its driver, is drawn by the car the
    driver sits in (the cab car above), else by the arrow's end. It used to
    be drawn at the first car's end always;
  - a route set from the console starts from the arrow's end. «Развернуть
    направление» turns it as before. It used to start from the first car's
    end always.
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
    An empty list clears them. Numbers above 10000 are the interlocking's
    own routes (2026-12-26, `docs/server.md`), cancelled the same way; a
    console before it shows them by that number.
- **`openrts_console_standing` (`0x45D7`, 2026-12-27)**, server → console
  just before the `console_next_reply` (`0x45F9`) it belongs to: which of
  the station routes a train can take stand set already (`docs/server.md`,
  "Станционные маршруты"). u32 train, u8 1 the other way, as the reply's.
  Then three lists, each u32 count and its routes: the marks (u32 the
  route's ID, u8 1 from its end, u8 by whom: 1 the interlocking's consoles,
  2 a map's route without a train, 3 the train's own); the chain of those
  set one after another ahead of the train; the routes on from the chain's
  end. A route of the last two is as in the reply, then u8 by whom (0: not
  set). What follows is a later version's. Nothing stands: not sent. The
  reply itself is as it was: consoles before it leave the package and work
  as before.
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
  aloud, not on the radio, bit 3 heard directly: the place follows, bit 4
  a dispatcher's console on the selector, not on the radio: relayed to the
  consoles in the same talk alone, native-signalling-implementation.md,
  "The selector's voice", bit 5 on the station radio's channel, "The
  station radio's channel" below),
  text_u16 the speaker's nick, u8 gain and u8 signal (0..255 for 0..1, the
  server's for this listener), u32 the speaker's distance from this
  listener in metres (the server's, between two players' places;
  `0xFFFFFFFF` none: a dispatcher), with bit 3 the speaker's place (i16
  tile x, i16 tile z, f32 x, y, z as his `player_pos`), u16 length and the
  Opus bytes (none with the end alone). By UDP while the player's datagrams
  get through ("Positions by UDP"; the server takes `0x45DE` by UDP too),
  else TCP. What a player sends of the distance and the place is not
  taken: the server puts its own on. Between peers of the protocol's
  revision 6 the talk's number and the frames before this one follow
  ("Voice at a poor link" below).

The server decides who hears a talk and how loud, the listener mixes:

- two players by the distance between their places (`player_pos`, the
  camera's): the gain falls from 1 at the speaker's place to 0.2 at 10 km
  (straight), the signal from 1 to 0; beyond 10 km, or a place not known,
  nothing (the user's figures, 2026-12-06: no open standard for the
  locomotive-to-locomotive reach of the train radio was found);
- a dispatcher is heard everywhere at 0.7 and hears everyone so (one
  dispatcher for now: the user's 60..80 %), within his radio zone when he
  has one;
- **a dispatcher's radio zone (2026-12-12, testers: several dispatchers of
  their own stations, and the organiser's server on a computer without a
  graphics card):** circles on the route's map, set by the dispatcher
  himself at his console: Track control, a right click anywhere on the
  map, "Зона радиосвязи" ("Radio zone"): "Добавить круг N км вокруг этой
  точки" (the radius set above it, 5 km at first), "Убрать круг…" the
  point is in, "Очистить зону: весь маршрут". A circle put is changed on
  the map: a right click inside it, "Редактировать круг" ("Edit the
  circle"), and only then (the circle orange) it is dragged by any point
  inside to move, by its edge for its radius (in 50 m; a click, the cursor
  not 3 px off, changes nothing); the zone goes to the server as the button
  is let go. Enter, Escape, a click outside it or "Закончить
  редактирование круга" ends the editing. A player outside every circle neither
  hears him nor is heard by him; no circles: the whole route, as before;
  two dispatchers reach each other everywhere, but a console plays the other
  dispatchers' talks only with "Слышать других диспетчеров" in its voice
  settings (off at first, 2026-12-12, the organiser: dispatchers of their
  own stations talked over each other; the console drops the frames whose
  speaker is a dispatcher, `viewer_state.ini`'s `voice_hear_dispatchers`).
  A player's chat line from inside the console's zone (by the player's
  last `player_pos`, as the server's zone takes it) is shown "[в вашей зоне]"
  on a green ground (2026-12-12, the organiser; "[в вашем круге]" before
  the rectangles); no zone: none marked.
  With a zone the console's chat window also lists the players in the
  game now inside it ("В вашей зоне радиосвязи (N): …": connected, not a
  console, by their last place).
  The console sends it to the
  server (`0x45DB` `openrts_radio_zone`: u8 the count, at most 16, and per
  circle i16 tile x, i16 tile z, f32 x, f32 z, f32 the radius in m, kept
  within 100 m..100 km) and keeps it for the route (`viewer_state.ini`'s
  `console_radio_zone`), sending it again when it comes; the server tells
  every console every dispatcher's (`0x45DA` `openrts_radio_zones`: u16
  the count, per dispatcher text_u16 his nick and his zone as above), the
  map draws his own green and the others' grey with their nicks. A zone
  goes with its console's connection.
  **Rectangles (2026-12-21, testers: on a varied route the dispatchers
  covered their stretches with many overlapping circles of different
  sizes; the user's decision: keep the circles, add rectangles that
  turn):** a zone has circles and rectangles, each rectangle given by its
  centre, length, width and angle; a player inside any of them is in the
  zone (zones are not chosen by stations or stretches). The same
  menu has "длина нового прямоугольника, км" and "ширина нового
  прямоугольника, км" (10 and 2 km at first) and "Добавить прямоугольник
  L × W км здесь": centred at the point, its length along the track there
  when one is within 40 px ("…, вдоль пути"), else along the map's x. It
  is changed as a circle: a right click inside it, "Редактировать
  прямоугольник", and then (orange, a square in the middle of each end
  and side, a round handle on a line past one end) dragged by any point
  inside to move it, by an end for its length and by a side for its
  width (the other end or side staying; in 50 m), by the round handle to
  turn it (in whole degrees); "Убрать прямоугольник…" takes it away. At
  most 16 circles and rectangles together; a rectangle's length and width
  within 100 m..100 km like a radius. The server still only filters.
  On the wire the rectangles go after the old form, which every server
  and console since v0.69.0 reads alone, leaving the bytes after it: the
  old form's circles are the zone's own ones first, then for each
  rectangle circles along it that cover it (the 16 shared out: one each,
  the spare ones one by one to the widest), so an older server filters by
  about the rectangle, a little more than it, never by "no circles: the
  whole route". Then u8 1 (the extension's version) and in `0x45DB` u8 how
  many of the circles are the zone's own, u8 the rectangles, each i16 tile
  x, i16 tile z, f32 x, f32 z (the centre), f32 length, f32 width (m), f32
  angle (degrees anticlockwise from the route's x, east, to its z, north:
  the way its length goes; 0..360); in `0x45DA` after the list, per
  dispatcher in its order, u8 its own circles, u8 its rectangles and them.
  A new reader keeps the zone's own circles and the rectangles and drops
  the standing-in circles; a zone without the extension (an older
  console's, an older server's list) is its circles, as before; an older
  console draws the circles standing for another's rectangles. No
  negotiation is needed: a console knows an older server by its list
  coming without the extension and says so in the menu ("Этот сервер
  старой версии: каждый прямоугольник он принимает как несколько кругов
  вокруг него…"). `viewer_state.ini`'s `console_radio_zone` keeps a
  rectangle as "R tile_x tile_z x z length width angle" among the circles
  (an older game skips it, a field not a number, and keeps the circles);
  the journal says "зона радиосвязи диспетчера X: кругов — N,
  прямоугольников — M" (`net::RadioRectangle`, `in_radio_zone`,
  `radio_rectangle_circles`, net/voice.hpp);
- at most 5 talks a listener at once (`voice_channels`): a new one beyond
  them is not sent him; one that ended or went quiet for 0.5 s frees its
  place; at most 60 frames a second a speaker, 100 at once (what a stalled
  link held comes together);
- a player gone out of reach while another talks gets the talk's end;
- heard directly, not by radio (2026-12-06, the user's: the helper does
  not hear his own engineer through the radio): a player within 15 m of
  one talking on the radio (`voice_near`: the same cab or section) gets
  his voice at full gain with his place; a talk **aloud** (a key of its
  own) reaches only the players within 50 m (`voice_aloud_reach`), with
  the place, no one farther and no dispatcher (a dispatcher's "aloud" goes
  by radio: he is nowhere in the world).

On the listener's side (`ChatWindow`) each talk is a stream in the mixer
(`AudioEngine::open_stream`): it waits for its reserve before it plays and
again whenever it runs dry (60 ms, more on a poor link: below), lost frames
(UDP) are made up from the next one's correction data or by Opus's
concealment, and the voice comes as the train radio gives it
(`audio::RadioVoice`, the setting "As the train radio",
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
cab was all but unheard. The others' voices have volumes of their own
(0..200 %), within the game's sound volume; since 2026-12-10 their 100 % is
twice what it was (the old 100 % is 50 %, 200 % four times it): in a loud
cab the dispatcher went unheard (testers). Since 2026-12-12 they are three
of the sound mixer's categories (`sound.md`, "The mixer"): the radio's,
the dispatcher's and one heard directly (aloud, or within 15 m). The old
one ("radio_volume", before it "voice_volume") is taken over by all three
as it sounded.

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
starts another. With another window in front or the game minimised the
keys are read as Windows has them (`platform::held_anywhere`; testers
2026-12-12: minimised, the radio heard but sent nothing): "The keys work
with another window in front" in the voice settings, on at first
(`voice_keys_background`). Who is talking stands in a row of its own
above the lines, two lines high whoever talks (it moved the lines). The voice settings' "Hear myself through the radio (a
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
100%, signal 100%; 0 frames restored, reserve 60 ms"; heard directly
"voice: … talked aloud 2.3 s (0 frames lost), heard directly 0 m away; …"),
the server each talk it relayed
("voice: … talked 2.1 s, heard by 1"). Checked live 2026-12-06 on
Kuban_RTS: Alice aloud and Carol on the radio where Bob stood: Bob heard
both directly, the dispatcher Carol alone by radio, the records' table
said "aloud" and "by radio".

### Voice at a poor link (2026-12-27)

At the event of 2026-12-26 the voice of players with 2 to 17 % of their
datagrams lost came with holes, nearly all of one or two frames in a row,
and a dispatcher's was missing whole stretches while his TCP stood (his
console had the voice by TCP alone). And a hole found in the code, not met
that evening: the server took a player's UDP for alive by his hellos, so
with no way back to him the voice and the positions went nowhere. What was
done:

- **The frames before, again.** From the protocol's revision 6 a frame of
  `openrts_voice` goes on after its Opus bytes: u8 the talk's number (the
  sender's talks counted, wrapping), u8 how many repeats, each u8 how many
  frames back it is, u16 length and its Opus bytes. By UDP a datagram has
  the two frames before its own (`voice_repeats`): a loss of one or two in
  a row, nearly all there were, is brought back by the next one that comes.
  By TCP none are sent (the number alone). A talk's end is sent three times
  by UDP, nothing after it would have it again. At 24 kbit/s a
  datagram of the server's is some 220 bytes, 260 at most, of the 1200
  allowed; at the frames' own bound (400 bytes each) the older repeat is
  left out (`encode_voice`'s `largest`).
- **Put together by their numbers** (`net::VoiceCollector`, at the server
  for each speaker, at a listener for each he hears): a frame that came
  twice is taken once, one that came only in a repeat takes its place
  before the frame it came with, a late one of the talk before is dropped
  by the talk's number. Without the number (an older openRTS) a new talk is
  told by its start from 0, as before. (Until then a talk begun within half
  a second of one whose end was lost was not heard till its numbers passed
  the old one's.)
- **The server repeats too** (`GameServer::send_voice`): it relays a frame
  that came to it only as a repeat as any other, and to each listener of
  revision 6 by UDP adds the two before it, so the speaker's losses and the
  listener's are each brought back on their own way.
- **The consoles' voice by UDP**, the selector's and the radio's: offered
  after a console's login, with the same way back to TCP; the console's log
  has "net: the voice by UDP" and "net: the voice by TCP (no UDP answer)".
- **The way back** is told by the hello ("Positions by UDP" above): without
  it the server's voice goes by TCP.
- **The listener's reserve** (`audio::VoicePlayout`, one for the game and
  openrts-arm, `include/openrts/audio/voice_playout.hpp`; each speaker his
  own): how late a frame may come and still have its place. 60 ms, as until
  then, on an even link; the first frame that comes later raises it, up to
  240 ms (its lateness against the talk's earliest frame and 35 ms more,
  in steps of 20 ms). A talk that is playing gets the longer reserve where
  a frame is missing anyway (made up, and still waited for) and in the
  speech's pauses. After 10 s without need of it, it goes down by 20 ms
  every 5 s; that, and what a stalled link's burst left waiting (never over
  a second), is played off in the pauses, every other quiet frame left out.
  A speaker silent for a minute begins from 60 ms again.

A peer of an older revision gets and sends the voice as before, byte for
byte, and an older console no UDP; the server repeats an older player's
frames to the newer ones all the same. "frames lost" in the logs and in
`talks.csv` is what stayed lost, "frames restored" what the repeats brought.

Checked by `openrts.voice_link` (the server between a talker and two
listeners, their UDP spoiled as drawn: losses of one and, three in ten, of
two in a row; no network) and `openrts.voice_playout` (the reserve on drawn
arrivals). 60 s of a talk, 30 ms each way; the delay is from mouth to ear,
the way in it; "before" is a peer of revision 5 with the listener of
v0.79.0:

| Datagrams lost | Frames lost before | now | Delay before | now |
|---|---|---|---|---|
| none | 0 | 0 | 120 ms | 120 ms |
| 5 % to the server | 6.2 % | 0.17 % | 146 ms | 153 ms |
| 5 % to the listener | 4.9 % | 0.10 % | 133 ms | 158 ms |
| 10 % to the server | 10.2 % | 0.40 % | 145 ms | 160 ms |
| 10 % to the listener | 10.7 % | 0.40 % | 142 ms | 159 ms |
| 17 % to the server | 16.1 % | 0.90 % | 148 ms | 169 ms |
| 17 % to the listener | 17.3 % | 1.53 % | 148 ms | 165 ms |
| 17 % both ways, every tenth 30 ms late | 39.2 % | 2.73 % | 155 ms | 196 ms |

What stays lost is three and more in a row. With no way back from the
server the listener heard nothing before and hears every frame now, by TCP.
Not measured yet: a real poor link, and a dispatcher's voice before by TCP.

### The station radio's channel (2026-12-31, testers)

On one channel a shunting locomotive and the station's dispatcher waited
for their turn behind every train's reports, and a train's driver heard
shunting 10 km off. So the radio has two channels (`net::RadioChannel`): the
**train** one, all there was, everyone's at first, and the **station** one,
for shunting. A talk and a radio call go on the one their speaker chose.

- **The choice.** The button beside "On the radio" in the chat's window
  ("Channel: train (Shift+Del)", "Channel: STATION (Shift+Del)"), or
  Shift+Delete with the game in front and no line being written. Remembered
  (`viewer_state.ini`'s `voice_channel`); a game begun on the station
  channel names it for 10 s over a folded or hidden chat, a switch for 5 s.
  Switched while talking, the talk ends and another begins on the new one.
  "ON THE AIR: the station channel" while talking; the lines of those heard
  on it begin with "[station]", and with both heard the others' with "[train]".
- **Heard.** A player hears the channel chosen, or both with "Hear both
  radio channels" (off at first, `voice_hear_both`). A console hears both,
  each with a switch and a volume of its own, 0..200 % (the voice settings;
  `voice_hear_train`, `voice_hear_station`, `voice_train_volume`,
  `voice_station_volume`); a console choosing a channel it had switched off
  has it on again.
- **Who hears a talk on it** (`GameServer::how_heard`): two players within
  4 km (`net::voice_station_reach`; full near, a fifth at the edge); a
  dispatcher everyone in the station radio's zone and they the dispatcher,
  at 0.7; two dispatchers where their zones of it have a place in common
  (`net::radio_zones_touch`; one with no zone meets every other), and as on
  the train channel only with "Hear the other dispatchers". Next to the
  speaker (15 m), or aloud, a voice is heard directly whatever channel each
  is on. The dispatchers' selector is not the radio and has none.
- **Its zone** is a second set of circles and rectangles: the map's right
  click, "Station radio zone", with the same means as "Radio zone" (drawn
  blue, the train radio's green, the others' in a bluish grey with "(station
  radio)" after the nick; a new circle 2 km, a new rectangle 4 x 1 km). None
  drawn, it is as the train radio's zone. Kept for the route
  (`console_station_zone`, in `console_radio_zone`'s form, which stays as
  it was). On the wire it goes after the rectangles' part, whose readers up
  to v0.81.0 leave what follows: u8 1 (this part's version), then in
  `0x45DB` u8 how many circles, them, u8 how many rectangles, them; in
  `0x45DA` the same per dispatcher in the list's order. With none drawn
  there is no such part and the bytes are as before.
- **On the wire**, protocol v2's revision 8 (`station_channel_revision`):
  bit 5 of `openrts_voice`'s flags is the station channel, only between
  peers of that revision; the client says which channels it hears
  (`radio_channels`, 82: 1 a bit each, 1 the train's, 2 the station's), when
  that changes; until it does, and for every older client, the train's
  alone. The server sends nobody a talk or a call of a channel not heard, so
  the five talks at once are of those heard.
- **With an older openRTS** (v0.81.0, revision 7) and RTS: such a client is
  on the train channel, hears nothing of the station's but a speaker next to
  it (without the bit), and its bit 5, if any, is not taken. A server of an
  older revision has no such channel: the button is off and says "Channel:
  train (old server)" (of protocol 1, "(protocol 1)"), the voice settings
  that there is the train channel alone, a remembered choice is said once
  in the chat and kept for another server, talks and calls go on the train
  channel, no station zone is sent.
- **Kept and logged.** The records (`server.md`, "Voice records"): "by the
  station radio" in `talks.csv` and the tag `OPENRTS_CHANNEL`; the server's
  journal: "voice: Alice talked 2.1 s, heard by 1, the station channel", a
  call's line likewise, "station radio zone of dispatcher D: 1 circles, 0
  rectangles". The game's: "net: the radio: the station channel heard".

For a hump's console the channel needs nothing more: it is a console's
choice like any other. openrts-arm has the selector alone, no radio.

### The radio call (2026-12-13, testers)

A call on the train radio is an action of its own, not a tone at every
press of the radio's key (testers: with a beep at each press the air would
be all beeps). It is the first piece of a fuller train radio (closed
channels with the station dispatcher, the shunting radio within a station,
channels switched, the caller on the dispatcher's console, a radio
window); its message carries the channel and an addressee for that.

- **The key and the button.** Delete (Insert, or none and the button
  alone: "The radio call's key" in the voice settings,
  `viewer_state.ini`'s `voice_call_key`), pressed, not held, and only with
  the game in front (Delete and Insert are every program's keys, unlike
  the talk's, not read in the background) and not while a line is
  written; the chat window's "Radio call (Delete)" beside "On the radio"
  and "Aloud". Its label says what stops it: "Radio call: again in 3 s",
  "Radio call: this server has none (protocol 1)".
- **The message** is protocol v2's `radio_call` (20,
  `net::v2::RadioCall`): the client sends it bare; the server fills in the
  caller (his user id, nick, a dispatcher or not, the train in his
  `player_pos`, its number and name) and sends it to those who would hear
  his voice by radio now, by the voice's rules (`GameServer::how_heard`,
  shared with the voice: a dispatcher within his radio zone, two players
  by the distance between their places up to 10 km, dispatchers to each
  other everywhere; a v2 connection of a player in the game or a console),
  each with how he hears it (gain, signal, distance), and back to the
  caller with `echo` and how many it reached. Not by the server's voice
  setting: a call is no voice. One call in 4 s a caller
  (`net::v2::radio_call_interval`), the rest dropped without an answer; the
  client offers the next one a second later still. A call with `to` goes
  to that nick alone (nobody's client sends one yet). It goes on the
  channel its caller chose (0 the train radio's, 1 the station radio's,
  2026-12-31, above), to those who hear that one, next to the caller too; a
  channel not known is dropped. With such a server the lines name it:
  "Calling: Alice, train 2104 (station channel)". The server's journal: "radio call:
  Alice from train 3 (No. 2104), heard by 2". A server of protocol 1 has no
  call: there is no message to carry it (the button says so); an older
  openRTS server of protocol 2 drops it unread. After 3 s without the echo
  the chat says "No answer to the radio call. Try again." (2026-12-21:
  before, it always said the server took no calls, also when the answer
  came late from a server that takes them); "This server takes no radio
  calls (an older openRTS)" only when the server's welcome names a version
  before v0.72.0 and no call was answered in this game.
- **Heard.** The caller hears his own tone at once; a listener hears it as
  loud as the server says he hears the caller (from half of the call's
  volume at the reach to all of it near), in the voice's mixer category
  (the dispatcher's, else the radio's), one tone at a time (a new call
  cuts the one sounding); "Calling: Alice, train 2104 (Ласточка)",
  "Calling: dispatcher D" or "Calling: Alice" (on foot) stands first in the
  row of who talks for 12 s and comes as an amber line in the chat (folded
  or hidden, the window shows it in its corner with the last lines). The
  caller's chat says "Your radio call was heard by 2." or "Your radio
  call: nobody heard it (nobody within reach).". The voice off in the voice
  settings ("Voice: hear and talk") silences the tones, the lines stay. A
  console shows each call heard as a notice in the bottom right corner
  beside the approach bell's (amber, 12 s; a click: the map to the
  caller's train, `TrackControl::show_train`), and drops the other
  dispatchers' calls unless "Hear the other dispatchers" is on, as their
  talks.
- **The sound** (`viewer/src/radio_call.cpp`): a mod's
  `SOUND/OPENRTS/RADIO/radio_call.wav`; else the tone of the locomotive
  radio station's "ДСП" button as RTS's locomotives have it, read from the
  installation (never shipped with openRTS): the first locomotive folder
  under `TRAINS/TRAINSET` with `sound/tchm_dcp.wav` (their cab sounds'
  "Радиостанция" stream plays it for the radio's "ДСП" button: 1400 Hz for
  2.3 s, then 900 Hz for 1.8 s; the same file in every RTS locomotive that
  has it); else a two-tone call made by openRTS (1400 Hz 0.5 s, 900 Hz
  0.4 s). The game's log says which.

## Weather and clock (openRTS's own)

Server → openRTS players and consoles, at a login with the world and at
every change (docs/weather.md, "Network"; docs/server.md):

- `0x45FA` `openrts_weather` (`net::OpenrtsWeather`): the weather that
  stands or the dynamic weather (its seed, settings and clock);
- `0x45EF` `openrts_clock` (`net::OpenrtsClock`): how fast the clock runs
  and the season;
- `0x45D8` `openrts_weather_effects` (`net::OpenrtsWeatherEffects`,
  2026-12-20), 14 bytes: u8 how hard the rain and snow fall (0 as the
  weather, 1 a drizzle, 2 rain, 3 a downpour, 4 the own amount, 5 a
  blizzard), f32 the own amount (0.1–3), u8 the wind (0 the route's
  environment's, 1 set), f32 its speed (m/s, 0–40), f32 the bearing it
  blows from (degrees, 0 north, 90 east). Longer bodies are read for these
  fields (later fields may follow); a shorter one, a strength or wind kind
  not known or a number not finite is dropped. The player's own strength
  and wind stand until it comes; an older openRTS drops it.

## Protocol v2 (openRTS's own, v0.72.0)

Step 1 of `net-protocol-v2.md`: openRTS's own protocol beside RTS's. One
game speaks one of them: the server's `--protocol 1|2` (2 by default;
`SessionSettings::protocol`, `ServerOptions::protocol`,
`TcpServer::set_protocol`). The client tries v2 and falls back to RTS's by
itself (`RtsConnection::connect`, `Protocol::automatic`).

**The opening.** The client sends v2's preamble alone, 14 bytes:
`6F 52 0E 00 00 00 'openRTS' 02`. It reads as an RTS package of id 0x526F,
so a server of RTS's protocol (an older openRTS, one in protocol 1, RTS's
own) answers "not a login", `04 47`, and closes; the client logs in again
the old way on a new connection. With nothing behind the preamble such a
server answers before anything else arrives (with the hello behind it, it
read the hello as a broken package and dropped the connection, its answer
often lost). Since 2026-12-20 only that answer (`04 47`, the legacy
refusal) sends the client to RTS's login: with no answer at all it tries
the opening once more on a new connection, then says "the server does not
answer" (`LoginResult::no_answer`) instead of logging in the RTS way (at the
event of 2026-12-19 a v2 server under load answered late, and the RTS login
that followed was refused as "another version of the protocol"). An RTS
login a v2 server refuses (`0x4705`) is said as that
(`LoginResult::rts_on_v2`), not as another version. A v2 server answers with the same preamble from its reading
thread; then the client sends its hello and frames go both ways. A server in
protocol 2 refuses RTS's login with `0x4705`.

**Frames** (`openrts/net/v2/frames.hpp`): a varint size, then a varint
message type and its fields. A zero size, a frame without a type, a size
over the limit or a size varint of more than 10 bytes ends the connection.
The server takes frames up to 4 MiB from a client (`client_frame_limit`, told
in the welcome); the client takes up to 64 MiB.

**Messages** (`openrts/net/v2/messages.hpp`): the Protocol Buffers wire
format written by hand (`openrts/net/v2/codec.hpp`): tag = field << 3 |
wire type (0 varint, 1 fixed64, 2 bytes, 5 fixed32), unknown fields
skipped, so a newer peer's additions do not break an older one.
`protoc --decode_raw` reads a dumped body.

| Type | Message | Fields |
|---|---|---|
| 1 | hello (client, first) | 1 oldest revision, 2 newest, 3 program, 4 nick, 5 role (0 player, 1 console), 6 password, 7 features |
| 2 | welcome | 1 revision, 2 program, 3 user, 4 route, 5 description, 6 season, 7 weather, 8 counts (packed), 9 largest frame, 10 the server's silence limit (ms; revision 4) |
| 3 | refuse | 1 reason, 2 text, 3 the server's oldest revision, 4 newest, 5 the openRTS version the server asks for |
| 4 | bye (either way) | 1 reason, 2 text |
| 5 | ping (either way, every 2 s) | 1 sequence, 2 sent (µs, the sender's steady clock) |
| 6 | pong | 1 sequence, 2 sent, 3 answered (µs, the answerer's steady clock) |
| 7 | legacy | 1 RTS package id, 2 its body, 3 and 4 a per-car package's stamp: the train and its structure version (2026-12-14) |
| 16 | train_structure (server) | 1 train, 2 version, 3 lasting car numbers (packed), 4 RTS uids (packed), 5 turned cars' indices (packed) |
| 17 | train_gone (server) | 1 train, 2 its last version |
| 18 | structure_digest (server, every 5 s) | 1 trains (packed), 2 their versions (packed) |
| 19 | structure_ask (client) | 1 trains (packed) |
| 20 | radio_call (either way; "The radio call") | 1 caller, 2 nick, 3 dispatcher, 4 train, 5 its number, 6 its name, 7 channel (0 the train radio, 1 the station radio, revision 8), 8 to (a nick), 9 gain and 10 signal (f32, absent 1), 11 distance (m, absent none), 12 echo, 13 heard |
| 21 | coupling_ask (client, revision 2) | 1 train (the asker's), 2 the other, 3 its front met, 4 the other's front met, 5 and 6 the structure versions the asker saw (absent: not known) |
| 22 | cut_ask (client, revision 2) | 1 train, 2 car (cut before it), 3 the part that leaves is the cars before the cut, 4 close the end cocks, 5 hold the couplers open, 6 the structure version seen |
| 23 | structure_refused (server, revision 2) | 1 the ask's type, 2 train, 3 reason (0 other, 1 not his, 2 no such train, 3 changed since, 4 too far, 5 the same train, 6 no coupling there, 7 moving), 4 text |
| 24 | world (server, revision 3) | 1 the server's clock at its cut (µs), 2 a package each (a `legacy` body: from the empty 0x4600 to 0x4608, the weather, the rain's strength and the wind, the clock, a console's signal units and segments), 3 a train's structure each (a `train_structure` body), 4 a look each (a `legacy` body) |
| 25 | mod_event (either way, revision 3) | 1 name (`<mod>/<event>`), 2 its values packed as the mods pack them |
| 26 | mod_event_latest (either way, revision 3) | as `mod_event`; unreliable: the sender keeps only the latest of a name |
| 27 | mod_list (server, revision 3) | 1 a mod each: 1 id, 2 version, 3 name, 4 its bundle's hash (xxh3-128, 32 hex digits), 5 its size |
| 28 | mod_ask (client, revision 3) | 1 id, 2 hash, 3 offset |
| 29 | mod_part (server, revision 3) | 1 id, 2 hash, 3 offset, 4 the bundle's size, 5 data (64 KB at most), 6 error (`unknown`, `changed`, `offset`) |
| 30 | form_open (server, revision 3) | 1 form, 2 the mod whose files its links read (absent: none), 3 the document's path there, 4 title, 5 document (RML), 6 model (a JSON5 object), 7 not closable, 8 width, 9 height |
| 31 | form_model (server, revision 3) | 1 form, 2 the members changed (a JSON5 object) |
| 32 | form_close (server, revision 3) | 1 form |
| 33 | form_event (client, revision 3) | 1 form, 2 name, 3 value, 4 a field each (1 name, 2 value) |
| 34 | form_closed (client, revision 3) | 1 form |
| 35 | world_objects (server, revision 3) | the world's objects of the mods (`mods-api.md` §1.12): a JSON5 text the mods' host packs, not fields |
| 36 | train_sound (either way, revision 4) | 1 train, 2 its structure version, 3 a car each: 1 car, 2 slot (absent 3), 3 the eight values (32 bytes, f32 little-endian), 4 travelled (f32), 5 volume (f32, absent 1) |
| 37 | player_place (either way, revision 4) | 1 user (the server's; the client's own: absent), 2 train (absent: in no train), 3 car (its index in the train), 4 x, 5 y, 6 z (f32: the eye in the car's shape space, m), 7 heading (f32, rad about the car's up axis, 0 its front) |
| 38 | junctions (server, revision 5) | 1 the switches' indexes (packed varints: the TDB node less one, as `0x460A` has it), 2 their branches (packed), 3 their locks (packed; absent: none locked) |
| 39 | player_at (server, revision 5) | 1 user, 2 his place: the 40 bytes of the relayed `0x462D` after the user (the train he is in, the camera's tile, place and view) |
| 40 | car_destinations (server, revision 5) | 1 all of it (what was told before forgotten), 2 a place each, with 1: 1 its number, 2 name, 3 its tracks, 4 purpose, 3 a car each: 1 car (its WagonId), 2 action (0 nowhere, 1 to be loaded, 2 to be unloaded, 3 off the map by an exit: an older peer reads it as 0), 3 by hand, 4 the place's number |
| 41 | level_crossings (server, revision 7) | 1 all of them (what was told before forgotten), 2 a crossing each: 1 its number, 2 state (0 open, 1 closing, 2 closed), 3 with 1: its items of the track database (packed) |
| 42 | tape_part (client, revision 8) | 1 tape (the client's number for it, from 1), 2 the zip's bytes in all, 3 offset, 4 data (32 KB at most); the next piece after the answer |
| 43 | tape_answer (server, revision 8) | 1 tape, 2 state (0 go on, 1 all taken, being decoded, 2 decoded, 3 refused), 3 where to go on from, 4 text: with 2 what was found (a JSON5 object, `tape.md`, "Handed in for decoding"), with 3 why |
| 44 | stores (server, revision 8) | 1 all of them (what was told before forgotten), 2 an open store each: 1, 2 its tile's x and z, 3 its transfer's UiD, 4 how full, 0..1000 (`cargo.md`, "Open stores"); whole to who comes in, then once a second what changed by 0.5 % or more |
| 45 | works (server, revision 8) | 1 all of them as JSON, UTF-8 (`industry::WorksStocks::whole`; what was told before forgotten), 2 a stock each: 1 the works, 2 its cargo, by their places in that JSON, 3 kg (`cargo.md`, "Works"); whole to who comes in and after a change, then once a second what changed by 100 kg or came to nothing |
| 80 | rail_codes (server, revision 8) | 1 all of them (what was told before forgotten), 2 a train each: 1 its id, 2 under its front, 3 under its rear, each: 1 the code (0 none, 1 КЖ, 2 Ж, 3 З), 2 metres to the block's border ahead that has no signal (absent: a signal ends it); an end left out: openRTS does not code the rails there, the cab reads the signals. Only from a server that lights zones (`signalling-file.md`), whole to who comes in, then the trains whose code changed; the metres again every 5 s |
| 81 | player_body (either way, revision 8) | 1 user (the server's; the client's own: absent), 2 stance (absent: no figure, the free camera; 1 standing or walking, 2 seated), 3 train (absent: on the ground), 4 car (its index in the train), 5, 6 the tile's x and z (on the ground), 7 x, 8 y, 9 z (f32: the soles, seated: the seat; in the tile, in a car in its shape space, m), 10 heading (f32, rad about the up axis, 0 its +z). Told when the figure comes or goes, at most four times a second while it moves, every 5 s at rest; the server hands it to the players of revision 8 within 2 km, the end of a figure to all of them (`net-protocol-v2.md`) |
| 82 | radio_channels (client, revision 8) | 1 the radio's channels it hears now, a bit each (1 the train radio, 2 the station radio; 0 or absent none); till said, the train radio alone ("The station radio's channel") |

The revision is 8 (7 from 2026-12-28, 6 and 5 from 2026-12-25, 4 from 2026-12-20, 3 from 2026-12-18, 2 from 2026-12-14, 1 before). The hello offers a range;
the server takes the newest both speak (`common_revision`) or refuses with
its own range. Revision 2 adds the couplings and cuts asked of the server
("Couplings and cuts by the server" below); with revision 1 they go as
before. Revision 3 (2026-12-18) adds the world as one message and the
server's clock ("The world and the clock" below); with revision 2 the world
comes as before. Revision 3 carries the script mods' messages too (types
25–35, "The script mods' messages" below; none to an older peer).
Revision 4 (2026-12-20) adds a train's sound values in one message and the
server's silence limit in the welcome ("Keep-alive and drops" below), and
(2026-12-21) a player's place in the car he rides in ("Players in trains"
below). Revision 5 (2026-12-25): a console's
consist put by its cars (`0x45F3`, `server.md`) carries each car's loads
after its notes, and only to a server of revision 5 (an older one drops a
place with anything after them, so it gets the place as before, without
the loads); the server tells where the cars go to be loaded and
unloaded (`car_destinations`, `cargo.md`, "Destinations"): all of it
after the world, then the cars that changed, a second apart at most often. Only the
server sends it; from a client it is left. And the server
packs two things it says again and again (`junctions`, `player_at`: "What
the server sends" below; an older peer gets the packages as before).
Refusals:
other, revision, not a hello, bad nick, nick busy, not admitted, full, wrong
password, consoles off, not a dispatcher, broken. Goodbyes: other, kicked,
flooding, the server stops, taken over (the nick logged in elsewhere),
timed out, broken.

**Which versions are let in** (2026-12-27, testers: players and dispatchers
of an older openRTS did not see what the server did, and each such case was
taken for a fault). A server lets in openRTS from its own version on, the
game and the dispatchers' АРМ alike: the hello's program says the version
("openRTS 0.80.0", "openrts-arm 0.80.0"; an АРМ up to v0.79.0 said none and
is taken for 0.79.0). An older one gets `refuse` with the reason "revision" and field
5, the version asked for; the start menu, `openrts.log`, a game that logs in
again and the АРМ say which version the server takes and which this one is.
An openRTS of before 2026-12-27 does not know the field and says that the
server speaks another revision and that the game or the server needs an
update. The numbers alone are compared: a nightly build is of its last
version. A newer openRTS is let in while a revision is common; another's
program is not checked. `--old-versions` (`server.md`) lets in all. By RTS's
protocol the login says no version: nothing is checked there.

**RTS's packages in envelopes.** Every package not yet ported goes as
`legacy` (its id and body as before), both ways, so the whole game plays
over v2 already. The client's `send()` and `receive()` wrap and unwrap them;
the server's `TcpServer::send` wraps each RTS frame it is given, each with
its own superseding key as before.

**Pings.** Both sides ping every 2 s and answer at once from their reading
threads (the round trip is not held up by a busy tick); the client's first
ping goes at once and four more follow a quarter of a second apart (since
revision 3: the server's clock from the start). A side that has
heard nothing for 45 s ends the connection (15 s before 2026-12-20; "Keep-alive
and drops" below): the server says goodbye (timed out); the client shuts its
socket and the game gets `server_down`.
The players' panel shows the protocol and the ping; the server's player
list keeps each one's program, round trip and refused packages.

**Identities.** Train numbers are never given twice in a session (before:
the lowest free, so a late couple, position or uncouple from one player hit
the new train of that number). They stay below 2³² while RTS-format packages
carry them as u32. Every car has a lasting 64-bit number
(`TrainCar::lasting`, `net/v2/ids.hpp`): given when the server makes the car,
kept through couplings and cuts; a car from a saved placement keeps its own
when no other car has it.

**Train structures.** After each package it handles and each tick, the
server compares every train's cars (lasting numbers, uids, turns) with what
it last published; a train that changed gets the next version and a
`train_structure` to the v2 players in the game and the consoles; one that
is no more, a `train_gone`. A player gets every train's structure right
after the world (revision 3: in it). Every 5 s a digest lists every train's version; a client
asks again (`structure_ask`) for those it has another version of. With
revision 1 the clients still change trains' cars themselves (couplings,
cuts), so the viewer only compares: a train whose cars differ at two
reports in a row is written to the console ("train N has … cars on the
server, … here").

**Couplings and cuts by the server** (revision 2, 2026-12-14; step 3 of
`net-protocol-v2.md`, "State ownership" 5). The client no longer couples or
cuts on its own:
- a meeting whose couplers would lock (`resolve_contacts` with
  `ask_couplings`) holds ours at the other train as at a wall (two of ours
  go on at a common speed) and asks (`coupling_ask`, the ends that met, the
  versions it saw), once a second for a pair till the answer; the car
  menu's "Couple" asks the same;
- a cut from the car menu, Track control or the test key asks (`cut_ask`:
  the car, which part leaves - the driver stays with his cab -, the cocks
  and couplers);
- the server checks that the asker is of the train's crew (its owner, one
  of its owners, at its controls), that the versions are still the trains'
  (both drivers asking at one meeting: the second finds it made), that the
  ends are within 30 m on its copies of the trains, and for a cut that
  there is a coupling there and the owner's fresh motion is under 1 m/s;
  then makes it with `couple_trains` / `cut_train` and tells everyone, the
  asker too (`couple` / `uncouple`, no local part id: the part has the
  server's id at once), and the new structures; or answers
  `structure_refused` with why, said on the asker's screen (not when the
  other's ask came first);
- the client makes it only when the server tells it: `NetSession::coupled`
  joins the trains, `uncoupled` cuts with the cocks and couplers it asked.

A broken coupler still cuts on the owner's computer (its train's physics
are his) and is told as before. A revision 1 client next to revision 2
ones couples and cuts itself as before; the first coupling the server
takes wins, as between two older clients.

**Stamped per-car packages** (2026-12-14, step 3; fields 3 and 4 of the
`legacy` envelope, which older peers skip). A package that addresses cars
of a train by their place in it can arrive after the train's cars changed
(a coupling or a cut made on the server meanwhile): car 3 is another car
then. The client stamps such packages with the train and the structure
version its cars of it were written for, and the server drops one whose
train has another version now, or whose cars changed since the last
version it published (a fresh hash of them: a coupling in the trains' step
is published on the next tick). Dropped ones are told in the journal once
a minute per player and package and counted per player
(`UserSummary::stale`; no window shows it yet).
- Stamped: `car_cargo`, `openrts_car_action`, `openrts_doors`,
  `openrts_train_state`, `train_pos`, `openrts_train_motion` by TCP (its
  datagrams go unstamped), `derail`, `openrts_car_view`, `sound_trigger`,
  `sound_values`, `sound_state`, `car_light`, `car_state`,
  `openrts_helper_cars`.
- The version is the one the client's own cars of the train match (the
  server's in order, by uid; `NetSession::match_stamps` each frame before
  the sends), not simply the newest it was told: the structure and the
  `couple` / `uncouple` that made it arrive by different queues, and a
  package for the old cars under the new version would be taken.
- A train of ours whose matched version moved on sends its looks, lights,
  sounds, doors and views again under the new stamp (some under the old
  may have been dropped).
- Cars not as the server's for over 3 s (a client's record gone apart):
  its packages go unstamped, as before stamps, said once in the log, rather
  than every one dropped. Unstamped packages (version 0, older clients) are
  taken as before.

**One writer per train.** The server drops a package about a train from one
who does not drive it (its owner, one of its owners, a helper on it), told
in the journal once a minute per player and package, counted in the player
list:

- the train's motion and visible state (`train_pos`, `train_pos_forced`,
  `train_stands`, `openrts_train_motion`, lights, sounds, `car_state`, car
  views, signals passed): its driver; motion of a train the server runs, no
  one;
- `train_wake`, `derail`: its driver or a console; nobody's train, no player
  (the server steps nobody's cars since 2026-12-14, below);
- `couple`: one of the two trains his, or both nobody's; `uncouple`: the
  train his or nobody's (another's is asked of its owner by the car menu,
  `openrts_car_action`, which stays open);
- cargo (`car_cargo`, since 2026-12-14; open to all before): its crew (its
  owner, one of its owners, a helper on it: the engineer of a train the
  server runs loads it at the industries), anyone for nobody's cars, a
  console; no player for the server's TRAFFIC. A player's openRTS loads at
  its pickups its own trains, the one it is aboard and nobody's cars, so
  the rule refuses only what another program might send.

**Every motion on the server (step 3, 2026-12-14).** The server program
runs the trains it gives openRTS players with `--server-runs-trains` or the
start form's checkbox (on by default from v0.74.0 to v0.76.1, off again
since 2026-12-23: the trains' DLLs on the server gave many bugs;
`ServerOptions::server_runs_trains` off for those who embed the server);
its TRAFFIC it ran already. Nobody's cars (STATIC, LOOSE, left, cut off) are its own
bodies too: standing asleep at no cost, woken and moved by a train running
into them (coupled when the locks catch, else shoved by the buffers) or a
player's push (`openrts_push`, set on its copy as for its own trains), their
places sent to everyone as its own trains' are. Before, they were walls on
the server and moved by nobody. In the trains it steps:

- a coupler that breaks is cut there after the step (`cut_train`'s
  `broke`: the hoses torn, the couplers left closed), the part a train of
  its own, TRAFFIC's or nobody's as the train was, told to everyone as any
  cut, with a journal note; before, the train went on whole;
- a derailment goes to everyone (`0x4636 derail`: the cars off, their
  rolls), once more each time one more car comes off, kept for those who
  join; before, it was only in the journal;
- the trains it runs keep their own state every 30 s as a player's openRTS
  sends its own (`0x45FB`), so a placement saved keeps their air, cabs and
  DLLs, and a train given to the server with a state kept (a placement's,
  its last player's openRTS's) goes on from it (`own_state_into`: of the
  same cars only) instead of RTS's air from the start.

**The engineer's hands on a slow link** (2026-12-25; what step 3 left
unmeasured, `net-protocol-v2.md`). The game as the engineer of an ЭД9М the
server ran on Kuban, through a link of 150 ms ± 50 ms each way (the bots'
link alone: `openrts-bots --count 0 --listen <port> --delay 150 --jitter
50`; a round trip of 350 ms), its controller stepped by
`OPENRTS_MP_HELP_STEPS` and traced by `OPENRTS_MP_HELP_TRACE`, the train's
drawing by `OPENRTS_NET_TRACE`:

- *The levers.* Before, a switch his hand moved waited for the server's
  cab: it began to move 0.46 s after the hand (the median;
  0.55 s at worst), and of two steps pressed 0.1 s apart the
  second was lost 4 of 6 times (it was worked out from where the
  server's cab still had the switch). Now the switch of the engineer of a
  train the server runs is where his hand put it in the same frame
  (`TrainView::helper_hand_shown`): its node moves there at the .sd's
  AnimTime, as the DLL host moves it, the next press steps on from there,
  and the server's cab takes it over once it shows the switch there (or
  after `helper_hold()`, 1.5 round trips and 0.25 s, within 0.25 to 2 s,
  and the lever's way: its DLL refused the hand, or something else moved
  it). Measured on the same link: the lever begins to move
  34 ms after the hand (100 ms at worst), the
  server's cab has it there 0.47 s after, the second of two
  steps 0.1 s apart lost in none of 6 pairs, the lever drawn back towards
  where it was in no frame. Not predicted: a lever dragged by the
  mouse (no state to step to), and a helper's hand on another player's
  train (the answer comes through the engineer's game; how long that takes
  is not known there). `OPENRTS_MP_HELP_PREDICT=0`: as before.
- *The train.* His own train is drawn from the server's motion as any
  train the server runs (`RemoteMotion`, timed positions): behind by the
  positions' interval and how late they come, 0.52–0.56 s on this link,
  never more than 1 s. It ran evenly: over a third of a second (10 frames)
  the metres drawn were within 3–4 cm of the server's speed on
  average, 20–30 cm at worst, away from the moments the computer,
  busy with other work, held up the game and the server together for 1.5
  to 2.3 s. After such a hold-up the lag stood at its limit of 1 s and came
  back down over about a minute: the positions that waited for the game's
  long frame count as late (`FastClock::late` is measured at the frame
  that takes them, not at their arrival), and the train was drawn half a
  metre back once as the positions came after the hole. Not changed: the
  lag's limits and how the lateness is measured are as 2026-12-18 left
  them.

**The world and the clock** (revision 3, 2026-12-18; step 2 of
`net-protocol-v2.md`, items 4 and 5).

- *The world in one message.* A player of revision 3 asks for the world as
  before (`0x4608`); the server publishes every train's structure first and
  cuts the world at that moment into one `world`: the snapshot's packages
  from the empty `0x4600` to `0x4608`, the weather, the clock, a console's
  signal units and segments, every train's structure with its version, and
  the looks the server keeps (below). Nothing changes between its parts, and
  the structures no longer come after it (`GameServer::send_world`). The
  client's connection hands the parts on in order (`receive()`: the
  packages, then the looks; `messages()`: the structures), so the game, the
  bots and the console take it as before; `RtsConnection::world_taken()`
  tells its size and parts, written to the log once. Revision 2 and RTS's
  protocol: the packages one by one as before.
- *The looks the server keeps* (item 4: never by asking the owner). Of each
  train, as they last went out: each car's whole view (`openrts_car_view`,
  served with its flag "whole"), its pantographs and engine (`car_state`),
  its exterior sound's values and state (`sound_values`, `sound_state`,
  slot 3), an RTS owner's lights one by one (`car_light`), the passenger
  doors (`openrts_doors`). From the owner's packages as they pass (after
  the writer's and the stamp's checks) and from the trains the server runs
  as it sends theirs (`keep_look`). Kept by the car's lasting number
  (2026-12-25; by the car's place in its train before, and forgotten when
  the train's cars changed): a coupling or a cut moves the cars between
  trains and their looks go with them, served for the train and the place
  each car has now. A car taken in the other way round has its view's pipe
  ends changed places (`openrts_car_view_turned`: they are by the train's
  front); the passenger doors are kept as each car's byte. A car no train
  has any more is forgotten. They are whole for a train the server runs or
  nobody's, and for a player's once each of its cars has a view kept (every
  5 s each car's whole view goes anyway).
- *The ask for a look* (`state_request` mode 2, as `rts1.exe` and openRTS
  ask when they lay a train out or it comes within 3 km again): answered by
  the server from what it keeps while the looks are whole, the owner not
  asked, for every player whatever his protocol, a revision 3 player's
  right after his world too (the user, 2026-12-18: a client that resyncs is
  answered from the server's keeping; there was a 30 s silence after the
  world at first): at most once in 2 s a train to one player, one asked
  sooner answered once the 2 s are up; else the owner is asked as before
  (an RTS owner always: it sends no views). Before, a train the server runs was
  not answered at all: its looks came with the next whole, within 5 s.
  After a coupling or a cut the game lays the train out anew and asks for
  its look: the server answers that too since 2026-12-25 (the cars brought
  their looks along), the owner not asked; before, the owner was asked, and
  the lights of the cars taken in were dark until his answer.
- *The server's clock.* Its steady clock in µs, the one its pongs answer by.
  The client takes every pong as a sample (`net::v2::ServerClock`): the
  ping left at `sent`, the server answered at `answered`, the pong came back
  at `back`; the server's clock read `answered` at the middle when both ways
  took as long, at most half the round trip off. Of the last 8 the one with
  the shortest round trip says it best (a pong held up behind the world only
  lengthens its round trip). The offset used is the first pong's at once,
  then moved at once into what the best one allows and within that eased to
  its middle at most 0.5 ms a second, so the trains drawn by it never jump.
  `RtsConnection::server_clock()`; the log says once how near it is known.
- *Motion on one time line.* `0x45EE` gets a trailing `u64` from the server
  (`OpenrtsMotion::server_us`; older readers skip it): the server's clock at
  the place given. Its own trains': now less the step time due and not yet
  stepped, so the stamps lie as far apart as the steps. A player's: put on
  the server's clock as it came (`net::v2::SenderClock`, the receiver's
  estimate above made once, on the server: the sender's times kept as they
  are among themselves, placed by the earliest arrivals, eased at most 2 ms
  a second; the arrival taken in the socket's thread, `NetEvent::at_us`).
  The viewer times a remote train's samples by it (on its own clock by the
  offset) once the clock is known: every train on one time line from its
  first sample. Before, each train's first arrival set its clock, and a
  joiner's first samples, held up behind the world, set the delay drawn
  behind for minutes (eased 2 ms a second); now only how late they come
  lately does (halved in some 14 s, at most 1 s), and of the backlog taken
  in the frame of the first only the newest counts (on Kuban over the
  loopback: drawn 0.28–0.44 s behind from the start, was 1 s for the first
  20 s).
- Not yet: interest management (the world carries every train's looks; the
  relays stay within 3 km of a player's camera, as before).

**The script mods' messages** (revision 3, 2026-12-18; `mods-api.md`
§1.11). Added to revision 3 before its release, no revision of their own
(the user, 2026-12-18). A peer of revision 2 gets none of them: the server
sends them only to players of revision 3 (`GameServer::send_mods_message`);
the game sends them only to a server of revision 3.

- *A mod's net events* (`net`, `mods-api.md` §6.8): `mod_event` reliable,
  in the stream's order with everything else; `mod_event_latest` for an
  unreliable event: the sender keeps only the latest of a name waiting and
  a receiver given several in one batch hands on the last. Both go over the
  same TCP connection (no UDP yet). The server takes a player's as his and
  checks it (`MaxSize`, `MaxRate`, the values unpacking) before a handler
  sees it; it sends each player 64 KB a second of them at most (all the
  mods together, 4 MB waiting at most).
- *The server's mods' client parts:* each of its mods (all but `server/`
  and the content folders) as one bundle, `<data>/server/mod_bundles/<id>.zip`,
  named by its xxh3-128. `mod_list` goes to a player of revision 3 as he
  comes and again when a mod is reloaded with other files; he asks for the
  bundles he lacks piece by piece (`mod_ask`, 8 on their way at most, 16
  waiting at the server), and the server answers each with one `mod_part`
  of 64 KB at most, 2 MB a second a player. A bundle reloaded meanwhile is
  answered `changed` (the new list has its new hash). The player checks the
  hash and keeps it in `<user data>/server_mods/<hash>.zip`: a bundle kept
  is not downloaded again.
- *Forms:* a document in RML with a data model (a JSON5 object) the server
  opens at a player: a server mod's (`ui.ShowTo`) or the server's own
  (`FormService::open_own`, the dispatcher's blanks later). `form_open`
  carries the document's text and its model; `form_model` the members
  changed in a tick, one message a form; `form_close` closes it. The
  player's button comes back as `form_event` (its name, value and the
  form's fields), his closing as `form_closed`. The server takes a reply
  only for a form of his own, 20 a second, 64 fields of 4 KB at most; a
  player has 32 forms open at most, a document and a model 256 KB each.
  A player who leaves has his forms closed.
- *The world's objects* (`world_objects`, stage 4 of the mods, added
  2026-12-18; `mods-api.md` §1.12): after each tick the server sends each
  player his share of the server's mods' objects: those new to him whole
  (their components and replicated fields), the changes of those he has,
  the ids of those gone or no longer near him. The body is a JSON5 text the
  mods' host packs and reads (`mods/src/object_modules.cpp`), 256 KB a
  message at most, 512 KB a second a player; the objects go before the
  mods' `net` events of that tick. Stage 5 (2026-12-18): the cars' mod
  components go in it too, a record naming its car (`car`: its
  `WagonId`).

**Keep-alive and drops** (revision 4, 2026-12-20). At the event of
2026-12-19 (50 players, 42 at once, the server behind a relay) players fell
out in turns: TCP to some of them stood still for a minute or two while
their positions by UDP went on, their queues grew to hundreds of MB, and
the old rules kicked them as silent or as flooding, often both.
- *The silence limit* is the server's: 45 s by default
  (`--silence-limit`, `ServerOptions::silence_limit`). The welcome tells it
  (field 10); the client waits as long, never less than its own 45 s
  (`RtsConnection::silence_limit_ms`). Any byte by TCP counts, a ping too
  (the server's reader hands pings on to the game after answering them).
- *Let go at once.* A player timed out, kicked, flooding or taken over is
  let go there and then (`GameServer::let_go`, `Transport::drop`): what
  waited for him is thrown away, his goodbye the only thing left to send,
  and if his link does not take even that in 2 s the socket is shut. The
  server writes one line for it, never a line a package.
- *TCP stuck while UDP comes.* The server keeps when it last heard a
  player by TCP and by UDP apart; nothing by TCP for 15 s
  (`ServerOptions::tcp_stall_limit`) while UDP still came in the last 3 s
  writes "TCP stuck" once and lets him go (timed out); his openRTS logs in
  again by itself. The client does the same from its side: no TCP bytes
  for 15 s while its datagrams come (`RtsConnection::Drop::tcp_stalled`).
  Not a dispatcher's console, on either side: its voice alone goes by UDP
  and openrts-arm does not log in again by itself; it waits its TCP out.
- *The client's queue keeps the newest.* Each per-car value has its own key
  (sound values, car lights, car states: train and car; a train's position,
  doors, a train's sound message: the train; a player's place: one), so a
  stalled link holds one of each, not every one since the stall
  (`RtsConnection::queue_stats`: replaced, dropped). Sound triggers older
  than 5 s and voice older than 1 s are dropped
  (`RtsConnection::set_expiry`; openrts-arm's voice too since 2026-12-27).
  The server's queue to a player does the
  same for a car's sound values, a train's sound message and a junction's
  state (the junctions are told again 40 every 0.25 s; a stalled player's
  queue holds one of each junction, not 160 a second).
- *A train's sound in one message* (`train_sound`, 36): the driver's
  openRTS of revision 4 sends all its train's sound values when one
  changes, one message instead of a 50-byte package a car. The server
  checks it as it checks the packages (the sender drives the train, the
  structure version), keeps each car's values for joiners, and passes it on
  to players of revision 4 as it is and to older ones as a package a car.
  An older driver's packages go to everyone as packages. The client hands
  the message to the game as packages too. Trains the server runs send
  theirs the same way.
- *The flood rule.* A player of RTS's protocol keeps RTS's rule (5 000
  packages in 5 s, 2 500 of them sound). A v2 player is judged by token
  buckets: 1 000 packages a second with a burst of 30 000, 500 sound values
  a second with 15 000, 1 MB a second with 32 MB. What waited during a
  stall arrives at once and does not count as a flood; a steady flood still
  gets the goodbye (flooding) and one line in the journal. The game shows
  the goodbye's reason, not "the server stopped".
- *The way back.* When the connection breaks without a final goodbye
  (timed out, TCP stuck, the link gone), the viewer keeps the world loaded
  and logs in again by itself (`viewer::NetRejoin`): "The connection to the
  server is lost, reconnecting… (attempt N)", a try every 2 s, 5 s each,
  for a minute. The server takes the nick as the same player's
  (`login()`'s takeover), so his train is his again and his role as before;
  the session goes on with the new connection and its world
  (`NetSession::restart`). Kicked, flooding, the server stopping, the nick
  logged in elsewhere, a wrong password or another version: no way back,
  the game says why and goes to the menu. After a minute without luck: to
  the menu with the reason.
- *The train's speed on the way back* (2026-12-23, testers: a game ended by
  a crash, the train back where it was but standing). When a player's
  connection is lost his trains stand for the others (`train_stands`, the
  record's speed 0); the server keeps each one's speed then. Back within
  5 minutes (`owner_back_reach`), by the way back or a new start of the
  game, the world he gets has his train with that speed, and the game puts
  it running (`NetSession::resume_speed`, its controls as the server keeps
  them, `0x45FB`); for the others it stands till its positions come. Later,
  standing, as before; a position or a `train_stands` of it in between ends
  the speed kept.
- *Mixed versions.* A client of revision 4 and an older server (v0.75.1)
  agree on revision 3: the packages a car as before, the client's own
  silence limit, no welcome field. An older client and a new server: the
  same. A new client and an old one on a new server: each gets the sound
  its way. The keys of the client's queue, the expiry and the way back work
  with any server; the server's silence limit, the let-go and the TCP stall
  rule need the new server; the train's sound in one message needs both.
- *Players in trains* (`player_place`, 37; testers 2026-12-21: players
  in a moving train jumped about it, their place the camera's world place
  4 times a second while the train itself is drawn smoothly). A player
  riding in a train (its cab or salon, seated or standing, or on its
  outside; not the outside views, not on foot) sends with each
  `player_pos` his car (the server's train and the car's index in it) and
  his eye and heading in the car's shape space; once with no train when he
  leaves it. `player_pos` stays as it was (the server's map, the 3 km of
  the relays, older peers). The server checks the train and the car,
  fills in his id and passes it to the players of revision 4 only. Their
  openRTS draws his name on its own copy of that car as it is drawn each
  frame, so he rides with it; without the car drawn there (too far, not
  loaded), or with no place for 7 s, by his world place as before. An
  older openRTS on either side: the world place alone, as before; the
  smooth place needs the new server and both games new.

**What the server sends** (2026-12-25; revision 5 for its first two
items). The packet dumps of the event of 2026-12-19 by kind
(`tools/mp-capture/mp_dump.py`; the busiest 10 minutes, up to 42
connections, 1 124 KB a second out, 19 300 packages a second): players'
places (`0x462D`) 24 % (134 bytes each, 84 of them the name), the trains'
fast motion by UDP (`0x45EE`) 20 %, sound values (`0x463D`) 17 %, trains'
places (`0x4603`) 8 %, the switches told round and round (`0x460A`) 8 %
(6 200 a second, 98 % of them the bytes of the round before), the
engineers' cabs (`0x45F6`) 8 %, the consoles' state 5 %, the voice 6 %,
cars' views 1.3 % (84 % of them the periodic whole, unchanged). The same
bytes as the last package of its key: 13 % of everything sent. What was
said again unchanged goes out less since (`ServerOptions::lean_sending`,
on; the console's `lean on|off`: off sends all of it as before, so one
build measures both):

- *The switches' round in one message* (`junctions`, 38; revision 5): the
  40 switches of a quarter of a second in some 125 bytes, not 40 packages
  of 17; the client's connection hands them on as the `0x460A` packages
  they stand for (`receive()`), so the game, the bots and the console take
  them as before. A route with fewer than 40 switches has each once a round
  (before: the same ones again to make 40). An older peer: the packages.
- *A player's place without his name* (`player_at`, 39; revision 5): the
  server sends another player's place whole (`0x462D`, with the name) the
  first time it tells a player of him since that player logged in, then
  the place's 40 bytes alone; the client's connection puts back the name
  it has and hands it on as `0x462D` (one whose name it never had is
  dropped). An older peer: whole each time.
- *The place of a standing train the server steps* (`0x4603`, with each
  car's): to openRTS's players every 15 s while it stands where they have
  it (before: every 1.5 s, the same bytes; with the trains standing, most
  of what the server sent). A moving train's place, one that changed and
  the one it stopped at go as before (every 1.5 s, a TRAFFIC train's every
  0.5 s), and so does a standing train's for 8 s after it changed: openRTS
  draws a train by its fast motion for 2 s after the last of it and leaves
  the places told meanwhile, so the one told at the stop alone could leave
  the train drawn some metres off until the next (2026-12-26). A TRAFFIC
  train made another kind, or given, on its way ends its motion as every
  stop does (`0x45EE` with speed 0): nobody's train is not told again, and
  openRTS drew it on. RTS's players, and everyone when the fast positions
  are off: as before.
- *The whole looks of a train the server runs* (each car's lights and pipe
  ends, its pantographs and engine): every 30 s, each train in its own
  turn (before: every 5 s). A change goes at once as before, the world
  carries them, an ask is answered from the server's keeping. When the
  train's cars change, or the server takes the train to run from a player
  (the others have its looks and doors as he last told them), they go whole
  at once, then every 5 s for 8 s, then seldom.

Left as it is: the engineer's cab (`helper_cab`, 2.6 KB each, up to 20 a
second: its gauges and timers change all the time, so it repeats nothing;
a smaller cab is a change of the helpers' stream itself), the consoles'
state, the fast motion and the sound values (they change while a train
moves; who gets them is interest management, `net-protocol-v2.md`).

The console's `packets counts [reset]` (`TcpServer::kinds()`,
`KindTraffic`) tells what went out and came in by kind since the start or
the last reset: how many, a second, the bytes, their share, bytes each;
TCP and UDP apart; an RTS package by its id (in a protocol v2 envelope
too), a protocol v2 message of its own by its type (the types this openRTS
does not know as one, `v2 ?`: a client may send any number).

Measured with the bots on Kuban (2026-12-26, nothing else running;
`openrts-bots --camera --check`, TCP only; 64 players, 24 trains, the
console's `packets counts` over a minute, "before" being `lean off` in the
same build, each in a run of its own, the same minute of it). S1: 16 trains the server runs, a driving bot in each, 8
TRAFFIC trains under way and 48 more cameras, each watching a train. S2: 24
TRAFFIC trains under way and 64 cameras:

| KB/s | S1 before | S1 after | S2 before | S2 after |
|---|---:|---:|---:|---:|
| trains' places (`0x4603`) | 502.1 | 196.4 | 897.1 | 772.1 |
| players' places (`0x462D`, `player_at`, `player_place`) | 217.5 | 75.8 | 760.2 | 252.2 |
| switches told again (`0x460A`, `junctions`) | 154.4 | 27.6 | 155.8 | 28.1 |
| engineers' cabs (`0x45F6`, `0x45E5`) | 357.3 | 329.6 | 0.0 | 0.0 |
| cars' looks (`0x45E8`, `0x463C`, doors, lights) | 105.0 | 17.1 | 0.0 | 0.0 |
| fast motion (`0x45EE`) | 56.3 | 57.2 | 228.5 | 229.2 |
| sounds (`train_sound`, `0x463D`, triggers) | 38.1 | 38.7 | 0.0 | 0.0 |
| the rest | 1.6 | 1.6 | 1.6 | 1.6 |
| **all** | **1432.1** | **744.0** | **2043.3** | **1283.2** |
| to a player | 22.4 | 11.6 | 31.9 | 20.1 |
| packages a second | 19362 | 5740 | 22275 | 12633 |

The four kinds lean sending touches, together: S1 979 → 317 KB a second, S2
1 813 → 1 052; the cabs, the fast motion and the sounds it leaves alone. The
bots' check lost nothing in any run. What is left in S2 is mostly the
places of the moving TRAFFIC trains (`0x4603` every 0.5 s with each car's
place, some 590 bytes, to players who have the train's motion 10 times a
second as well): 772 of the 1 283 KB a second.

**TLS on the port.** A connection that starts with `16 03` (a TLS hello:
https, a scanner) is no player: the server tells "looks like https, not
openRTS" once in 10 minutes with how many came, no connected and closed
lines for it.

**Behind a TCP proxy** (2026-12-21): with `--proxy-protocol <addresses>`
a connection from those addresses starts with the PROXY protocol's header
(version 1 or 2), the player's own address in it; server.md, "Behind a
proxy". The game's protocol after it is unchanged; the clients know
nothing of it.

**Placements** keep each car's lasting number (an `id` line after its
`car` line; older openRTS skips it), so a server restarted from its
autosave, or a train lifted and put again, keeps its cars' numbers.

**The packet dump** (`packet_dump.hpp`) keeps v2's own messages as kinds 7
(client to server) and 8 (server to client): a varint type and the body (a
hello's body is not kept: its password). `tools/mp-capture/mp_dump.py`
prints them by name.

## Bots

Headless players over the real protocol and sockets
(`openrts/net/bots.hpp`), the measure of the network's rework
(`net-protocol-v2.md`, item 16):

- `BotSwarm`: each bot logs in (protocol 2 by default, RTS's when the server
  speaks only that) as `<prefix><n>`, comes in without a train (an openRTS
  server lets an openRTS player watch), takes the world and keeps reading:
  it answers pings, keeps the trains' structures and asks again for those a
  digest says it lacks, as the game's client does. `report()`: logged in, by
  protocol 2, in the world, gone, failed, the pings' median and worst, the
  structures held, packages and messages received; since revision 3 the
  bots that took the world as one message, from asking to having it (median
  and worst), its size, the bots that know the server's clock, half their
  best round trip at worst and the worst offset found (against a server on
  the same computer, one steady clock, the offset is its error).
- `LinkProxy`: a TCP relay that holds every byte `delay_ms` plus up to
  `jitter_ms` each way, never out of order, at most `bytes_per_second`.
  TCP loses nothing, so a bad link shows as delays, jitter and stalls.
- `openrts-bots --server <host:port> [--count 16] [--prefix bot]
  [--seconds 60] [--delay <ms>] [--jitter <ms>] [--rate <bytes a second>]
  [--protocol auto|1|2] [--drive [--hand <ms>]] [--camera --route <the
  route's folder>] [--check] [--listen <port>]`: the bots against a
  server, a line a second; with `--delay`, `--jitter` or `--rate`, through
  a link of its own. 32 bots through 40 ms ± 20 ms on Kuban: all in the
  world in about 8 s, a round trip of 110 ms. `--listen <port>`: the link
  on that port, for a game to connect through (`--mp-connect
  127.0.0.1:<port>`); with `--count 0` the link alone, a line every 5 s.
- Cameras (`BotOptions::camera`, `--camera --route <folder>`, 2026-12-25):
  each bot says where its camera is as the game does (`0x462D` four times
  a second while it moves, every 5 s anyway; riding, its place in the car
  too): a driving bot rides its train, the others watch a train each, the
  trains shared out in turn. As the game, it asks for a train's look when
  the train comes within 2.9 km after being 3 km off. The places come from
  the track database of the route's folder (`BotOptions::place`). Without
  cameras the bots get no relays that go by distance and send no places:
  no measure of what a game costs.
- The check (`BotOptions::check`, `--check`; `BotSwarm::check()`): every
  bot keeps each train's place and its cars' looks as they come (a
  coupling or a cut: the train's looks dropped and asked for again, as the
  game does). At the
  end they are compared with the world a player joining then is given (a
  bot of the check's own, twice, 2 s apart): a train's place (a standing
  one's exactly, a moving one's within what it runs in 2 s) and each look
  the server keeps, byte for byte, for the trains within the bot's
  camera's range. Lost is what is off both times with the bot's own
  unchanged; the exit code 1 then.
- Engineers (`BotOptions::drive`, `--drive`, step 3): a bot given a train
  the server runs (the `helper` note "at its controls", user 0) sits at its
  controls as the game's client does: `helper_input` watch for its first
  car every second (the server sends that cab while it hears it) and a hand
  every `hand_every_ms` (operate on a control no cab has, `0xFFFFFFF0`: the
  whole way to the train's DLLs and back, nothing changed). `report()` adds
  the bots driving, their hands, the cabs and their trains' places that
  came back. `openrts.server` (`bots_drive_server_trains`): 8 engineers
  through 40 ms ± 20 ms, each given a train the server runs; their hands,
  their places, nothing refused, none lost, the server's tick measured. On
  Kuban 2026-12-14: 6 ЭД9М the server ran and 6 engineers through
  60 ms ± 30 ms, about 10 hands and 25 cabs a second each, none lost
  (`net-protocol-v2.md`, step 3).

## Tests

- `openrts.world_threads` (protocol v2's step 4, `net-protocol-v2.md`): the
  world's step the same, bit for bit, on 1, 2 and 8 worker threads and with
  the trains handed out as given, backwards and shuffled: a switch run
  through, a collision, a coupling, a cut, sleeping trains; a hash of the
  trains, the junctions and the events after each of 1400 steps; the worker
  pool itself (every job once, an order given, a job's exception told) and
  an island's random numbers. `openrts.world_order` (the trains' junction
  writes in any order) runs on 2 and 8 threads too.
- `openrts.net_v2`: varints (10 bytes at most, the tenth one bit), zigzag,
  fields (the Protocol Buffers example `08 96 01`), unknown fields skipped,
  broken data refused, frames fed byte by byte (a 100 KB one), the limits,
  every message there and back, a structure of 15 000 cars, revisions, the
  number counter; revision 3's world there and back (its parts in order, a
  field not known yet skipped, a broken part refused); the server's clock by
  the pongs (the first one held up 200 ms: its offset at once, then into the
  best one's bounds and eased 0.5 ms a second, no jump; a minute of uneven
  ways, some held up 400 ms: always within the best round trip of the
  truth, at the end within 5 ms); a sender's clock put on the server's (past
  its wrap, the spacing kept within 0.2 ms, at the earliest arrivals' delay,
  an older one by UDP put before the last, taken anew after a pause); the
  motion's server time read back, none in a client's 28 bytes; the mods'
  messages there and back (an event's packed values, the list, a part and
  its error, a form with its fields), one without its name or number
  refused; revision 4's train sound there and back (13 cars under 13
  packages' bytes, one without a train refused), the welcome's silence
  limit and an older welcome without it.
- `openrts.server` (protocol 2): the hello welcomed, refused when it is not
  first, with no common revision, from an openRTS or an АРМ older than the
  server asks for (told the version), an RTS login on a v2 server; structures
  with the world, lasting car numbers, train_gone, a new number after a
  removal, asked again; another's `train_pos` dropped and counted; pings,
  the round trip, the digest, the silent closed, the kick's goodbye; over
  the loopback, both protocols with openRTS's client (v2 alone to an RTS
  server refused, RTS's login to a v2 server refused, the fallback); 16 bots
  through a link of 30–50 ms: all in by protocol 2, in the world with the
  train's structure, pings at both ends, the structure gone when the train
  is taken off; a placement keeps a car's lasting number.
- `openrts.server` (revision 3, `world_for_joiners()`, `protocol_v2()`,
  `over_tcp(2)`, the bots): the world as one message (nothing in packages of
  its own; from the empty login to `0x4608`, the weather, the clock, every
  structure, a train given a moment before too); the looks kept as they
  pass: with one car's view of two the owner is asked, with both a joiner
  of revision 3 has them in his world (the views whole, pantographs,
  sounds, doors) and his ask for them goes unanswered, an older player's ask
  is answered by the server, the owner not asked; after a cut each part's
  look comes from the server, each car's view at its place now, and after
  they are coupled again both cars' in the one train, the owner never asked
  (2026-12-25; before, he was asked again); a player's motion on the
  server's clock (the first at its
  arrival, then as far apart as sent); over the loopback the world as one
  message and the server's clock within 5 ms; the 16 bots through the slow
  link each with the world as one message and the server's clock.
- `openrts.server` `mods_messages()`: a mod's event sent to a player of
  revision 3 and not to one of revision 2, his messages to the session's
  handler and the other's not; a form opened at a player and read back, none
  at the older one, the server's own form; replies: his own taken, another's,
  over 20 a second and too big dropped; a model change and a close sent; the
  player's closing told; his forms closed when he leaves; 32 at a player at
  most.
- `openrts.server` `network_steadiness()`, `transport_steadiness()`
  (2026-12-20): the silence limit in the welcome; silent 15 s still on, at
  45 s the goodbye, one line however long; a train's sound from a driver of
  revision 4 to a player of revision 4 as one message and to one of
  revision 3 as a package a car with the same values, not back to the
  driver, refused from one who does not drive it; an older driver's
  packages to a new player as they came; a burst of 12 000 at once not a
  flood, a steady 4 000 a second one, its goodbye at once and one line; RTS's
  rule for RTS's protocol; TCP silent 15 s while UDP comes let go and told
  once, pings and UDP staying; the same nick again: the old connection let
  go, the train his; an older server agrees on revision 3. Over the
  loopback through a stalling proxy: the server's welcome sets the client's
  silence limit, pings handed on, a train's sound at the client as a
  package a car, a stalled client's queue holding one value a key (6 000
  sent, at most 12 more queued) and dropping stale triggers, the newest
  values arriving once the link moves; a stalled client dropped by the
  server closed within seconds and its queue freed; TLS bytes on the port:
  one note, no player.
- `openrts.server` `looks_follow_cars()` (2026-12-25): two players'
  trains rear to rear, the second taken in turned: the look of the one
  train asked for comes from the server, four whole views at the cars'
  places now, the first train's as they were, the second's in the other
  order with their lights and their pipe ends changed places, the doors a
  byte a car with their cars, the first owner not asked; a car's doors for
  the mods by its lasting number after the coupling; a view turned there
  and back by itself (one without pipe ends, or cut short, left as it is).
- `openrts.net_v2` `compact()`, `openrts.server` `compact_messages()`,
  `over_tcp(2)` (2026-12-25, revision 5): `junctions` and `player_at`
  there and back (40 switches under a quarter of their packages' bytes, a
  locked one, lists of different lengths refused; a place in 44 bytes, a
  short one refused); the switches told again to a player of revision 5 in
  one message and to one of revision 4 as packages, each once a round;
  another player's first place whole, the next without his name, whole
  again after a new login, whole each time to revision 4; lean sending off:
  40 packages a round and whole places as before. Over the loopback: a
  second player's places reach the game one after another with his name,
  the switches as `0x460A` packages, and the server's count by kind
  (`TcpServer::kinds()`) shows one whole place, the rest as `player_at`,
  the switches as `junctions`.
- `openrts.server` `standing_places()`, `changes_at_once()` (2026-12-26):
  a standing train's place to openRTS's player every 15 s and to RTS's
  every 1.5 s, to both every 1.5 s with lean sending or the fast positions
  off, the place it stopped at at once. Trains that stood 40 s are cut,
  coupled, given to a player's openRTS, driven on by him, taken back by the
  server, taken off and put elsewhere, put anew and given at once, stopped
  on their way by being made another kind: a second after each (five after
  the last) what a player was told since he joined is what one joining then
  is given: every train, its kind, its cars, its place, its cars' looks.
  The player there takes what he is told as the game does: a train goes by
  its fast motion for 2 s after the last of it. Run by hand as well
  (2026-12-26, Kuban, 16 trains made by `generate` that stood for minutes):
  the bots' `--check` 1.5–6 s after each of 15 changes from the console, the
  points where trains appear among them, lost nothing; a watching openRTS
  drew a cut, a coupling, chocks, a train off the track and back within a
  frame or two. With the build of 2026-12-23 (revision 4): its openRTS and
  bots on this server, this openRTS and bots on its server, its bots and
  these by protocol 1: all came in and stayed, and the checks lost nothing
  (protocol 1 has none). The same server for 8 hours of the game's time (a check outside the tests: 12
  trains, 10 players, a train put, taken off, cut, coupled or a player in
  anew every 20 s): its memory and what it sends an hour are the same from
  the second hour to the eighth.
- `openrts.net_v2` `player_place()`, `openrts.server`
  `network_steadiness()`, `proxy_protocol()` (2026-12-21): a player's
  place in his car there and back, off a train in 2 bytes, a place not
  finite refused; relayed to a player of revision 4 with the sender's id,
  not to one of revision 3 nor back, a car past the train's end and a
  train not there dropped, off the train relayed, none taken from a
  revision 3 player. The PROXY header: version 1 (TCP4, TCP6, UNKNOWN,
  cut short, broken addresses and ports, no CR, past 107 bytes, an
  unknown protocol), version 2 (IPv4 with its TLVs skipped, IPv6, LOCAL,
  a Unix socket, versions and commands not known, too short, past its
  limit, cut short), an RTS package or v2's preamble no header, a
  loopback client marked; the trusted list (IPv4-mapped too, one that
  does not read refused). Over the loopback: from a trusted address the
  player's own address and his first package after the header, the
  connection's bytes and packets each way; from it without a header
  closed with a note, no player; from an untrusted one the header not
  read.
- `openrts.net` `protocol_fallback()`: a server that says nothing to the
  opening tried twice and said as no answer, no RTS login; an RTS-only
  server's `04 47`: RTS's login; RTS's login refused by a v2 server said as
  that.
- `openrts.net_rejoin` (2026-12-20): the viewer's `NetRejoin` against the
  server through a proxy that stalls both ways: the game gives the server
  up, the server lets the player go, the game logs in again by itself once
  the link moves and the world it gets has his train as his.
- `openrts.train_heads` (2026-12-20): the map's arrow. Moving, it is at the
  end the train goes towards, over its cab and the server; creeping under
  0.1 m/s counts as standing. Standing, it is at the end its active cab
  faces, or the server's head. `openrts.server`: a driver who turns round
  in his last car moves the head to the end his cab faces now, and the way
  set to back goes. With no active cab told, the last head and its car
  stay. A cab change clears the dispatcher's head; the consoles and the
  journal get one line for it, and none for the same cab told again.
- `openrts.server` `station_channel()`: who hears a talk and a call on each
  of the radio's channels, by what each client hears, the distance and the
  dispatchers' zones of each; clients of revision 7 among them (no bit, no
  call, their own bit not taken); a server of revision 7; the records'
  channel. `openrts.net`: the bit alone in the frame's bytes, the station
  zone after the bytes an older reader takes, zones that meet.
- `openrts.server` `radio_call()`: a call filled in by the server (not as
  the client wrote it), its train's number and name, to a player 4 km off
  at the voice's level with the distance, to none 16 km off, to the
  dispatcher at 70 %, back to the caller with how many heard it; the next
  one within 4 s dropped; the dispatcher's everywhere, then within his
  radio zone alone; a call from outside the zone reaching nobody, told so;
  another channel dropped; one to a nick to him alone.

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
