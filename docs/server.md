# The openRTS server

`openrts-server` is openRTS's own game server (roadmap step 6, stage 3).
This is its first mode, **Legacy on**: it speaks the RTS protocol, so the
original `rts1.exe` and openRTS clients log in to it as they log in to
`rts_server.exe`. How RTS's server behaves: `reverse/multiplayer.md`,
`reverse/multiplayer-protocol.md`. The client side of the same protocol:
`net.md`. Who decides what, and the plan for the server's authority:
`net-authority.md`.

Not yet:
- the openRTS protocol (Legacy off) and its settings for everyone;
- a scenario's traffic on the server (its paths and timetables, step 7):
  a TRAFFIC train goes the way the junctions lie ("Traffic");
- `rts_server_DSP.exe` consoles: they would get the player's login reply,
  not the `0x4501`.. they expect (not read yet).

## Running it

To update openRTS on the server's computer without the game:
`openrts-updater.exe` beside it (a window, no graphics card needed), or
`openrts-updater.exe --yes` from a script; then start the server again
and put the placement `autosave-previous` back (INSTALL_EN.md,
"Without the game").

```
openrts-server --route Kuban_RTS --root D:\Games\MDDRTS --port 800 --season summer --weather clear --time 10:00
```

| Flag | |
|---|---|
| `--route <folder>` | the route, a folder under `ROUTES` (case ignored) |
| `--root <folder>` | the RTS installation (the current folder by default) |
| `--port <n>` | 800 by default, as `rts_server.exe` |
| `--season`, `--weather` | `spring`..`winter` or 0..3; `clear`, `snow`, `rain` or 0..2, `storm` or 3: openRTS's thunderstorm (rain to RTS players, docs/weather.md) |
| `--time HH:MM` | the time of day at the start (12:00) |
| `--no-admit` | take no new players |
| `--old-versions` | openRTS and the dispatchers' АРМ older than this server are let in too; without it they are refused and told which version to have (2026-12-27; `net.md`, "Which versions are let in") |
| `--max-players <n>` | places: a new player beyond so many connected is refused (`0x4702`, as with `--no-admit`); one coming back under his nick and the dispatcher's consoles are not counted against it; 0 (the default): no limit |
| `--autosave <minutes>` | every train on the track saved as the placement `autosave` so often and at the stop (2 by default, 0 never); at the start the last run's kept as `autosave-previous` (Placements) |
| `--discord-join`, `--public-address <host:port>` | openRTS players' Discord profiles get "Join" with that address (none given: the one each player connected to); net.md, "Joining from Discord" |
| `--server-runs-trains` | the server runs the trains it gives openRTS players. Off by default again since 2026-12-23 (on in v0.74.0–v0.76.1: the trains' DLLs run on the server gave many bugs; the window's checkbox is off at every start, not remembered): each openRTS player's game runs the train given to him (`--client-runs-trains` still accepted). With it (their physics and DLLs here, the players their engineers at the controls; the train menu's "Runs it: its player's openRTS" gives the train to the player at its controls at once, 2026-12-13; car-architecture.md, step 5 part 6; the window's "The server runs the players' trains", the console's `serverruns on\|off`; a dispatcher's console sees the player at such a train's controls as its driver, one of its owners first, and giving it to him again changes nothing, 2026-12-12) |
| `--no-derail` | no train the server runs comes off the rails (2026-12-20): its own and the players' it runs, its TRAFFIC, nobody's cars; not on a curve too fast, not at a hard hit, not past the end of the track (the train stops there). For routes whose speed limits do not match their curves (the routes converted from ZDSim). The server decides it for its trains: the players' own setting is single player's only (train.md, "Derailment"). The start form's "Сход с рельсов" the same, remembered; the console's `derail on\|off` at any time; one line in the journal at the start says which. Known limit: with `--client-runs-trains` a train a player's openRTS runs derails as before (the protocol carries no such setting) |
| `--no-release-delay` | a route given up with a train at its signal is let go in seconds, not in 3 min (1 min a shunting one) (2026-12-26, testers): the interlocking's cancel and artificial release (4 s) and the server's own routes, whose junctions stay held only while the train is going: those it cannot stop short of and those up to the next signal. The start form's "Отмена маршрута перед поездом — с выдержкой времени" the same, remembered |
| `--tick-threads <n>\|auto` | how many threads step the trains the server runs (2026-12-25, protocol v2's step 4, net-protocol-v2.md): each train's exchange with its DLL host and its physics are a job on a pool of worker threads, the server's own thread one of them. `1` (the default): one train after another on the server's thread, as before; `auto`: the computer's cores less one; a number up to 64. The game is the same whatever the number: what the trains queue in their step (switches, events) is applied after all of them in a fixed order. With one of the diagnostic `OPENRTS_*_TRACE` variables of the trains' step set the server keeps to one thread. The console's `threads` at any time, `ticks` for the steps' times |
| `--no-fast-positions` | the players send their trains' positions as RTS, every 1.5 s, not 10 times a second (net.md, "Fast positions"; the window's "Fast train positions", the console's `fastpos on\|off` at any time) |
| `--udp-positions` | experimental: those positions by UDP on the same port number where it gets through, else TCP (net.md, "Positions by UDP"; the window's "Positions by UDP (experimental)", the console's `udppos on\|off`). The voice goes so too, a dispatcher's console's as well from protocol revision 6 (2026-12-27, net.md, "Voice at a poor link") |
| `--no-voice` | no voice between openRTS players and dispatchers, the text chat alone (net.md, "Chat and voice"; the window's "Voice between players and dispatchers", the console's `voice on\|off` at any time) |
| `--record-voice` | each talk kept, with the times of the talks ("Voice records" below; the window's "Record the voice") |
| `--no-tapes` | the drivers' tapes are not taken for decoding (tape.md, "Handed in for decoding"; the window's "Take the drivers' tapes for decoding", the console's `tapes on\|off` at any time) |
| `--packet-dump [file]` | every package in and out written from the start, for taking a game apart ("The packet dump" below; the window's "Packet dump", the console's `packets on\|off`) |
| `--packet-dump-keep <n>` | how many of a dump's 4 GiB files to keep (4 by default, 0..1000; 0: the dump stops at its limit as before 2026-12-20). "The packet dump" below |
| `--silence-limit <s>` | a player heard of nothing for so long is let go (45 s by default, 10..600; 2026-12-20). His openRTS learns it from the welcome and waits as long; net.md, "Keep-alive and drops" |
| `--proxy-protocol <address>[,<address>...]` | the server stands behind a TCP proxy that sends the PROXY protocol's header (2026-12-21; off by default): the players' own addresses read from it, only on connections from these addresses and required from them ("Behind a proxy" below) |
| `--dispatcher-password <text>` | the dispatcher's console from another computer logs in with it (none: only from this one; "The dispatcher's console (in the game)" below) |
| `--data <folder>` | where the server keeps its files (the route database it saves); openRTS's user data folder by default (`%LOCALAPPDATA%\openRTS`, or next to the program with a `portable.txt`), never the RTS installation |
| `--mod <id>` | a script mod the server runs (repeatable; 2026-12-18): `MODS_OPENRTS/<id>` or `<id>.zip`, or a pack with that mod's `mod.json5`; its `server/` and `shared/` run on the server with the permissions its manifest names, written in the journal at the start (mods-api.md). The console: `mods` lists them (state, time a tick, memory, timers, errors), `mod pause <id>` and `mod resume <id>`; a mod over 2 ms a tick on average is paused with a line in the journal. Since the same day also `mod reload <id> [fresh]` (its files read again, the new version run between two ticks; one that fails leaves the old one running), `mod settings <id>`, `mod set <id> <setting> <value>` (the admin's value, kept in `<data>/server/mod_settings/<id>.json5`; journaled with who changed it, the old and the new value) and `mod watch on\|off` (a mod whose files change reloaded by itself; on by default, the user 2026-12-18). A reload switches the mod and those depending on it together or not at all. A dispatcher's console from afar gets `mods` only, its `mod …` refused and journaled (the admin's alone): mods-api.md §1.9. Stage 2 (2026-12-18, mods-api.md §1.10): the mods read every train, the track, the players, the weather and the ground, and change them before the tick through what the console does; a mod's saved values are written beside the route's placements (`<data>/server/<route>/mods/<id>.json5`) with every autosave and at the stop, its files in `<data>/server/mods/<id>/`. Stage 3 (2026-12-18, mods-api.md §1.11): their `net` events reach the players of protocol v2 revision 3 (`mod_event`, `mod_event_latest`; net.md, "The script mods' messages"); each mod's client parts (all but `server/` and the content folders) are bundled in `<data>/server/mod_bundles/<id>.zip`, and the players download them as they come (2 MB a second a player) and run them; `ui.ShowTo` opens forms at the players (32 a player at most). A player of an older openRTS plays without them. Stage 6 (2026-12-18, mods-api.md §1.14): the debugger's `mod break <id> <file> <line>`, `mod unbreak <id> [<file> <line>]` and `mod breaks` (breakpoints that keep each pass's stack and locals; the server does not stop), also on the «Моды» tab |
| `--native-modules` | the mods' native modules (DLLs) may be loaded (2026-12-19; off by default): programs with full access to this computer, only from a mod put in `MODS_OPENRTS` by hand and only a file confirmed by its SHA-256 (mods-api.md, "Native modules"). The start form's checkbox the same, remembered; the console: `mod native` lists them with their hashes, `mod native on\|off`, `mod native allow <sha256>` |
| `--native-module <sha256>` | a native module's file confirmed for this run (repeatable). `mod native allow <sha256>` and the window's "Confirm this file..." add the hash to `<data>/server/native_modules.txt` (one a line), read at every start |
| `--mods-folder <folder>` | the folder whose `MODS_OPENRTS` and packs the script mods of `--mod` come from (2026-12-18; the RTS folder of `--root` by default): a server's own mods kept apart from the game's content |
| `--no-mod-watch` | the script mods' files not watched from the start (by default a mod whose files change is reloaded by itself; 2026-12-18); the start form's "Перезагружать скриптовый мод, когда меняются его файлы" the same, remembered; `mod watch on\|off` for the run |
| `--signalling-line <file>` | a line for the dispatchers' consoles (2026-12-18): a trainer's line of station diagrams with its own trains, kept for the АРМ's that log in as dispatchers (`openrts-arm --connect`); `arm-demo/sim-line.json5` beside `openrts-arm` is one. See "The consoles' line" |
| `--signalling-no-trainer` | the line's faults, trains and time are the server's alone (by default every console may use them) |
| `--signalling-route` | the native interlocking on the route itself (2026-12-18, experimental, off by default): its stations' routes, switches and signals kept by the server over the game's trains ("The interlocking on the route" below; console: `signalling`) |
| `--signalling-compare` | with `--signalling-route`: the route's own signals compared with the interlocking's, the differences in a journal (2026-12-28, off by default; "The two signallings compared" below; console: `signalling compare`) |
| `--signalling-lights openrts\|map` | with `--signalling-route`, on a map with zones in its `signalling.json5`: who lights their signals, openRTS (the default) or the map's scripts (2026-12-31; "Zones lit by openRTS" below; console: `signalling lights`). The form's "Огни в зонах карты" the same, remembered |
| `--command "<line>"` | a console line run at the start (repeatable) |
| `--run <s>` | stop after so many seconds (tests); runs at the console |
| `--no-window` | run at the console, without the window (`--route` needed) |
| `--capture <file.ppm>`, `--capture-at <s>` | the window's picture `s` seconds after the server started (3 by default), then it closes (a check; the window itself is not shown) |
| `--crash-test access\|exception\|thread\|stack\|abort` | crashes so on purpose at the start: a check of the crash report ("The journal and crash reports" below); `window`: the window's frame fails 3 s after the start, the server goes on ("The window") |

The start menu starts it too ("Сетевая игра", "Свой сервер": "Открыть
окно запуска сервера") with the RTS folder, its window (the port is set
there) and its log (`openrts-server.log` beside the settings) of its own;
"Подключиться к своему серверу" then joins 127.0.0.1 at the port its
window was last started with (`server_window.ini`), with the nick and the
role given in the menu.

It loads the route in about a second (Kuban: 1653 track nodes, 1951 signal
heads, 0.9 s) and then listens. Players connect with the start menu's
"Сетевая игра" or `openrts_viewer --mp-connect host[:port]`, or with
`rts1.exe`. Arguments and console lines are read as UTF-16 on Windows, so
Russian path names and messages work.

## The journal and crash reports (2026-12-12)

The testers: with many players the server fell and left no trace (the
window's journal was written by the window, a crash took the rest). Now
from its first line, in the window and at the console alike:
`<data>/server_logs/server_<date>_<time>.log` (`server/src/server_log.cpp`).
Each line goes straight to the file as it happens, with the date and the
time to the millisecond; nothing waits in the program, so a crash loses
nothing written before it. In it:

- the start: the version, the command line (the dispatcher password
  hidden), the computer's processors and memory, the settings of the
  route started, the window's video device (a server without a video card
  draws in software);
- everything the game notes (the window's journal), the console's
  commands and answers;
- each connection: its number and address, and why it closed (the other
  side, a receive or send error with its code, a package over the limit,
  closed by the server); a queue of what waits to be sent past 4, 16, 64
  and 256 MB (a player's link slower than what goes to him);
- once a minute a status line: connected, playing, dispatchers, trains;
  the steps' time on average and at most; KB/s in and out, packages a
  second; what waits to be sent in all and the longest queue with its
  connection; the server's memory, handles, threads and the computer's
  memory in use; a step over a second at once;
- a package the game cannot take (an exception in its handling) costs
  that package, not the server: its id, name, size, connection and the
  exception's text go into the journal;
- a train's derailment, one line a train (2026-12-21; testers: a train
  came off with no cause in sight): whose it is (the server runs it and
  who drives, TRAFFIC, nobody's, a player's), its cars off, why with the
  speed (the first car: a blow at its end with its force against what the
  car stands; a curve's radius with the speed the curve takes and the
  route's limit there; pulled over by the next car; off the end of the
  track; run into by the cars behind), the junctions under it with their
  branch (one thrown within 2 minutes: when and by whom), the trains
  within 200 m with how far and how fast;
- a train the server runs whose DLL host (`openrts-dllhost32.exe`)
  stopped (crashed, killed; 2026-12-21): its DLLs started again at once
  in a new host, anew (what they kept inside is lost, as on a train just
  taken; the train's air and run go on), with a line saying so; the
  fourth stop within a minute is not started again: the train goes on
  without its locomotives' DLLs, and a line says so. Before, the train
  stood with its DLLs dead and a line every step;
- a crash (`core/crash_report.hpp`, written on a thread of its own, so a
  stack overflow is reported too): the exception and the module+offset it
  was in, a C++ exception's type and `what()`, the thread, the memory,
  the stack (names from the `.pdb` beside the program; module+offset
  otherwise, looked up in the release's `.pdb`, kept by CI as
  `openRTS-windows-x64-pdb`), what the game's thread was doing (the
  package it handled, the step) and the last 256 network events; a
  minidump `crash_<date>_<time>.dmp` beside the journal (the newest ten
  kept). std::terminate (an exception nobody caught, also in a thread),
  `abort()`, a pure virtual call, an invalid CRT parameter and a corrupted
  heap count as crashes. The server then ends at once: no Windows error
  dialog holds its port, a script may start it again.

The game's crash report (stderr, the game's log) is the same code, without
the minidump.

## Behind a proxy (the PROXY protocol, 2026-12-21)

A server reached through a TCP proxy (a computer that forwards port 800
to the one the server runs on) may see every player at the proxy's
address: the journal and the window's "Игроки" show one address for all.
With `--proxy-protocol <address>[,<address>...]` the server reads the
PROXY protocol's header (version 1, a text line, or version 2, binary;
IPv4 and IPv6) at the start of each connection from those addresses and
takes the player's own address from it. Off by default: without the flag
nothing changes.

- Only from the addresses given (by commas; `::ffff:a.b.c.d` is the same
  as `a.b.c.d`): from any other address no header is read (it would be a
  player naming another's address), the connection goes on as without
  the flag.
- From them it is required, within 10 s: a connection from the proxy
  without a header that reads (none, cut short, broken, over its limit:
  107 bytes in version 1, 1 KB in version 2) is closed before it is a
  player, with a line in the journal at most every 10 minutes.
- The proxy's own connections (version 1 `UNKNOWN`, version 2 `LOCAL`: a
  health check) keep the proxy's address; so does a header that names a
  loopback address (127.x, ::1): logging in to the console without a
  password stays this computer's alone.
- UDP (`--udp-positions`) carries no header: it goes to its player by
  his token, as before.

What the proxy computer would need (not done on the project's server;
its forward today is WireGuard with a port forward, which passes no
header): a TCP proxy that opens its own connection to the server through
the tunnel and sends the header first, for example HAProxy:

```
frontend game
    bind :800
    mode tcp
    default_backend openrts
backend openrts
    mode tcp
    server home <the server's address in the tunnel>:800 send-proxy-v2
```

or nginx: `stream { server { listen 800; proxy_pass <the server's
address in the tunnel>:800; proxy_protocol on; } }`. Then the server with
`--proxy-protocol <the proxy's address in the tunnel>`. Both are changed
together: a header sent to a server without the flag breaks the start of
every connection (read as the player's first package), and a server with
the flag refuses connections from the proxy's address that bring none.

## The window

Without `--no-window` (or `--run`) the server opens its window, as
`rts_server.exe` does. The game steps on a thread of its own, every 20 ms
as without the window; the window reads and changes it under a lock, its
drawing outside it (2026-11-21: until then the game stepped once a frame,
and a computer without a video card, drawing the window in software, sent
the players' world seconds apart). On such a computer `--no-window` is
lighter still. Minimised, the window draws nothing and its console runs a
few times a second; a surface gone out of date is configured again
(2026-12-05: minimised or covered and given back at the same size, the
window was never drawn again and stood frozen till it was maximised;
testers). A frame the video card refuses (its memory full, its device
lost) no longer ends the server: the journal says so, the server goes on,
the title says the window is not drawn, and 5 s later the window gets a new
video device (10 s between tries after that). Until 2026-12-22 wgpu-native
ended the whole program on it (testers: a server and the game on one
computer with a 2 GB card, twice in an evening). It needs openRTS's
wgpu-native, which tells the refusal by the frame's status;
`--crash-test window` makes the window's frame fail 3 s after the start.

- **The start form:** the RTS folder (with "Обновить" to list its
  routes again; listed as the game's start menu finds them, the routes
  in `PACKS` and in the mods of `openrts.ini` too, since 2026-12-21), the route, season, weather, time, port (0: any free
  one), whether new players are taken, the places ("Мест в игре", 16 at
  first, 0 no limit), the dispatcher password (with it
  the dispatcher's console may join from another computer), "Вход через
  Discord" with the address for the players (net.md, "Joining from
  Discord"), "Скриптовые моды" (the script mods' ids by spaces, as
  `--mod`; 2026-12-18) with "Перезагружать скриптовый мод, когда меняются
  его файлы" (on; off as `--no-mod-watch`), "Сход с рельсов" (on; off as
  `--no-derail`, 2026-12-20: no train the server runs comes off the rails;
  the line under it says what each choice does), "Отмена маршрута перед
  поездом — с выдержкой времени" (on; off as `--no-release-delay`),
  "Пускать старые версии" (off; on as `--old-versions`), and
  the server's folder. The arguments fill it in. Started without `--route`, it
  is as it was last started (`server_window.ini` in the server's folder,
  the password too), but for the folder, port and password the command
  line gives.
- **Then the console on the route's map** (the same map as the viewer's
  Track control, `trackmap/`): the track, junctions, signals with their
  names, platforms, sidings, stations, the trains in the colour of their
  kind (player's, traffic, standing) with their numbers, names (since
  2026-12-13, as the players' maps), owners and speed
  and an arrow ahead of the head the way each faces (its locomotives with
  a red core: a train pushed from behind has the arrow at its cars ahead,
  the red engine at its rear, 2026-12-12; red since 2026-12-13, the dark
  core was hard to see), each train's route and the station routes' segments (waiting grey, set
  green, the train on it dark green). The names on it are kept apart
  (2026-12-21, testers: on a big route the trains' and the stations'
  names piled up into a mess): a name whose place is taken by another is
  moved round its thing (beside it, then farther off with a thin line back
  to it), the least important left out when there is no room (the picked
  train's first, then the trains', the stations', the platforms' and
  sidings', the signals'); a name keeps the place it moved to while that
  stays free, so nothing jumps as the map pans or zooms (the viewer's map
  the same; `trackmap/label_layout.hpp`). The wheel zooms, a right drag moves
  the map, the first train placed brings the map to it. A right click
  opens what can be done there:
  - a train: give it to a player or take it back, cancel its route,
    remove it;
  - a junction: a branch, lock against players or unlock;
  - a signal (its unit's report on top): set the aspect, open,
    automatic block, close, back to its default;
  - the track: "Поставить поезд" (the consist picked in "Поезда" first,
    then any found by part of its name), a route for the selected train
    to here (from its head, or its rear when the place is behind it),
    "Точка появления поездов" ("Points where trains appear");
  - such a point: "Поставить поезд сейчас", on or off, "Развернуть", its
    settings, "Убрать точку".
- **Placing a train** is seen first: the consist stands on the map
  outlined, its first car orange with a big arrow the way it faces, red
  where it does not fit or runs into a train; a bar over the map says
  which and how long. Drag it along the track, click another track to
  move it there, Left / Right nudge it 1 m (Shift: 10 m); "Поставить
  (Enter)" puts it (the server still refuses it on another train),
  "Развернуть (Пробел)" turns it, "Отмена (Esc)" drops it.
- **The tabs:**
  - "Поезда": the trains (number, id, kind, driver, cars, speed; a click
    selects one and shows it), the selected one's actions (a train gone
    is unselected), a new train: a consist (found by part of its name,
    Russian or Latin; a click on the picked one, or "Снять выбор",
    unpicks it) shown at a path's start to be put from there.
  - "Станционные маршруты", as `rts_server.exe`'s "Собрать маршрут": the
    train (picked here, in "Поезда" or on the map), its queue with each
    segment's state and cancel, and the routes it can take next from the
    end of its last segment, else from its head (a blue mark with an
    arrow on the map); "Направление" turns that way (it reverses there, or
    starts rear first). Main tracks first in green, onto a wrong track last
    in lilac, "[П]" and the length of a station track it goes onto, how far
    its start is. The one picked is drawn on the map (thick, with an arrow
    at its end and its name; the way to it thin) and the map shows all of
    it; the one under the mouse in orange. "Задать" (or a double click)
    queues it with "держать следующий" and the priority, and the list goes
    on from its end: to the next station and further. "Все маршруты
    станции" lists any of a station's routes; at the bottom every train's
    queue.
    A route that stands set already is in blue with who set it (2026-12-27,
    testers): "задан с АРМ" (from the interlocking's consoles), "задан с
    карты" (a dispatcher's route without a train), "уже задан поезду" (the
    train's own). With such routes ahead of the train "Продолжать от
    заданных маршрутов" is on: they stand first in the list, one after
    another, and the rest goes on from the last one's end. A click on one
    queues it and those before it; "Задать" queues them all and the route
    picked. Nothing is set twice: what stands stays as it is. Unticked, the
    list is from the train as without them. A route behind another driven
    train is marked, not gone on from: that train takes it.
  - "Сигналы": every signal of a type to manual / open / automatic block,
    the type shown as a train signal, restore the defaults, set as the
    defaults, save the route database (into the server's folder).
  - "Игроки": nick, state, trains, address; a message to the player or to
    everyone, drop the player. Since 2026-12-21 each connected player's
    traffic too: KB/s in and out, packets a second each way (the last
    second), MB in and out in all; the table scrolls sideways when the
    window is narrow. A packet: an RTS package or a v2 frame read, a
    batch written to the socket, a UDP datagram.
  - "Появление поездов" (2026-12-25): the points where freight trains
    appear, each with what it has and what holds it, the chosen one's
    settings and the limit of all ("Points where trains appear").
  - "Ленты" (2026-12-30): the tapes the drivers handed in, the chosen one's
    findings, "Show the tape" for it, whether they are taken, the button to
    their folder (`tape.md`, "Handed in for decoding").
  - "Моды" (2026-12-18): the script mods, each with its state, time a
    tick, memory, timers, handlers, errors and last lines, and the buttons
    "Приостановить мод", "Снова запустить мод", "Перезагрузить мод",
    "Настройки мода (N)" (a window with its settings from mod.json5, the
    admin's values kept in the server's folder), and "Перезагружать мод,
    когда меняются его файлы" (on by default; for this run, mods-api.md
    §1.9). Without mods it says where their ids go.
  - "Журнал": the server's log and a line for the console's commands
    (`help`), the same as at the console.
- **The Time and weather tab** (2026-11-23): the time with a slider (set when
  let go), the clock's speed (pause, x1, x60, x600, x3600), the season,
  the weather, the dynamic weather with its climate and pace (by the
  season or the sliders, how long a weather lasts and turns, another
  one): as the game's panel has them, for everyone. openRTS players' own
  controls are then greyed out with "В сетевой игре время, его скорость,
  сезон и погоду задаёт сервер" (until then a time set there went back
  at the next sync, testers). Since 2026-12-20 (the user) also "Сила
  дождя и снега" and "Ветер" (as the route's environment, or set by hand:
  its speed, m/s, and the bearing it blows from, with what that is in
  words), as the players' World tab has them: for every openRTS player and
  console (`0x45D8` `openrts_weather_effects`, docs/weather.md, "Network");
  a player's own are greyed out with "В сетевой игре силу дождя и снега и
  ветер задаёт сервер". Kept in `server_window.ini` (`precipitation`,
  `precipitation_amount`, `wind`, `wind_speed`, `wind_from`); the next
  start begins with them.
- **The bar on top:** the route and port, the server's time and setting
  it, pause, taking new players, how many play (of how many places), where the dispatcher may
  join from ("только с этого компьютера" or "откуда угодно, по паролю"),
  stopping the server.
  Under it what was last done, for 5 s (an error 10 s).

The log also goes to the console behind the window. The log, the answers
to the commands and requests and the routes' reasons are in the
interface's language, Russian by default (2026-12-03; `tr`/`trf`, the
server's texts in `ui/src/text_server.cpp` and `ui/src/text_console.cpp`,
the library `openrts_text` without ImGui). A TRAFFIC train is started
and stopped from its menu ("Traffic").

## The dispatcher's console

| Command | |
|---|---|
| `status` | route, time, pause, players, trains |
| `users` | players: id, connected or away, playing or in the menu, trains, the last place |
| `trains` | trains: id, number, kind, owner, cars, where, speed |
| `paths [text]`, `consists [text]` | what trains can be made from |
| `add "<consist>" <path> [number]` | a train standing at the path's start (STATIC); refused where another stands ("occupied by train N") |
| `place "<consist>" <node> <offset> <forward\|back> [number]` | a train (STATIC) with the front of its first car at a place of the track, facing along the node or against it |
| `assign <train> <nick>` | the player drives it (`0x4601`; the others get `0x4605` PLAYER) |
| `unassign <train>` | taken back: it stands as STATIC |
| `head <train> first\|last\|cab` | its head at its first or last car's end, or by its driver's cab: the end the cab he sits at faces, the last one told while he has none; a cab change clears the head set here (RTS's ТЧД "Голова сзади"; the window's train menu "Head"; docs/net.md "Head and way") |
| `way <train> ahead\|back\|auto` | standing: it goes head first next, or backs away from its head, or head first; moving, its way is what it does (the train menu "Way") |
| `kind <train> static\|player\|traffic\|loose` | its kind changed where it stands; TRAFFIC: the server drives it ("Traffic") |
| `traffic <train> go\|stop\|turn` | a TRAFFIC train goes or stops, or goes the other way next |
| `traffic <train> speed <km/h> [<up> [<down>]]` | its top speed and its rates up and down, m/s² (0: its own) |
| `traffic <train> couple on\|off` | it couples to the cars standing on its way, or stops short of them |
| `remove <train>` | deleted (`0x4602` 1); its owner is told first |
| `weather [clear\|snow\|rain\|storm\|dynamic [seed]]` | the weather while the game runs, to openRTS players and consoles (`0x45FA`, docs/weather.md); also the window's top bar ("Динамическая погода", "Другая": another seed) |
| `precipitation [weather\|drizzle\|rain\|downpour\|blizzard\|<0.1..3>]` | how hard the rain and snow fall for every openRTS player and console: as the weather, a drizzle, rain, a downpour, a blizzard or an own strength (`0x45D8`, docs/weather.md, "Network"; 2026-12-20); without a value, what it is |
| `wind [env \| <m/s> [<from>]]` | the wind near the ground for every openRTS player and console: `env` the route's environment's, or 0–40 m/s blowing from a bearing in degrees (0 north, 90 east) or `n ne e se s sw w nw` (also `с св в юв ю юз з сз`; none: the last one); `wind 7 nw`. The smoke, rain and snow follow it, the clouds keep the weather's (`0x45D8`; 2026-12-20) |
| `number <train> <number>` | its train number (`0x4605` to everyone, as `rts_server.exe` sends it when the console changes it: RTS numbers its cars by it); not one another train has |
| `move <train> <node> <offset> <0\|1>`, `chocks <train> none\|head\|tail\|both` | a standing train put again: elsewhere, or with chocks under its ends (Placements) |
| `resetstate <train> cold\|on\|running` | its kept state dropped (the air, the devices, the DLLs' memory its driver's openRTS sent): its next driver gets it cold, switched on or running, as a train just put down; its number and place stay. A train the server runs is put again in place and run anew (a new id, its owners kept). Not a train a player has: take it back first (2026-12-21) |
| `category <train> passenger\|freight\|other\|auto` | its category, the speed limits it obeys, set by hand (kept over couplings, cuts and a new number); `auto`: by its number and cars again ("Categories" below; 2026-12-21) |
| `lift <train>`, `lifted`, `lifted put <key> [<node> <offset> <0\|1>]`, `lifted forget <key>` | a train lifted off the track with its state and put again later, where it stood or elsewhere; the list; one deleted for good (Placements) |
| `name <train> [text]`, `notes <train> [text]` | its name (the console's map shows it after the number) and its notes, one line here (the console's train form takes several); `0x461A` to everyone and in the snapshot; no text: cleared |
| `say <nick\|*> <text>` | a message (`0x4611`) |
| `packets [on [<name>] \| off]` | the packet dump: on (into `packet_dumps`, a name or the date), off, or whether it writes ("The packet dump") |
| `packets counts [reset]` | what went out and came in since the start or the last reset, by kind of package and of protocol v2 message: how many, a second, the bytes, their share, bytes each; TCP and UDP apart; `reset`: counted anew from now (net.md, "What the server sends"; 2026-12-25) |
| `lean on\|off` | the server's sending without what repeats unchanged (on from the start; net.md, "What the server sends"), or all of it as before 2026-12-25 |
| `chat <text>` | a line in the openRTS players' and dispatchers' chat from the server (`0x45DF`, net.md, "Chat and voice"); the chat's lines to everyone are in the log |
| `voice on\|off` | the voice between openRTS players and dispatchers relayed or not; the players are told at once |
| `works [<n> <cargo> <t>]`, `works places` | the route's works: what each makes of what, what it has; the n-th given so much of a cargo; the places a works can have ("Works") |
| `stores [<n> <percent>]` | the route's open stores: the cargo, how full, tonnes; the n-th made so full ("Open stores") |
| `tapes [<number>\|on\|off]` | the drivers' tapes handed in and decoded, the newest last; one of them with all that was found; taken or not (tape.md, "Handed in for decoding") |
| `pause`, `resume` | `0x4616`; nothing goes out while paused, as RTS |
| `time [HH:MM[:SS]]` | shown or set (`0x460D` to everyone) |
| `speed [1\|60\|600\|3600]` | how fast the clock runs (1 to 3600): the server's time and its dynamic weather run so; `0x45EF` `openrts_clock` to openRTS players and consoles, who run their clocks alike, and the time again to everyone (RTS's players see it jump at each sync) |
| `season [spring\|summer\|autumn\|winter]` | the season: `0x45EF` to openRTS players and consoles at once; RTS's players take it when they log in again (the login's season) |
| `route <train> <signal> [signal...]` | a train's route, as the console's assembly: from the train's front (or its rear, running rear first) to the signal named so in the route database (its "литера"), through the others in turn, the shortest way; of several signals with one name the nearest along the way. Every junction on it is set, facing and trailing, and held: players cannot throw it until the train's rear has passed it (and 30 m). Its manual signals facing the train open ("Signals" below). A TDB item number works too |
| `route <train> cancel` | the route's junctions freed (they stay as they are), the signals it opened closed |
| `heads` | every signal head as the players get it: TDB item, aspect, draw state, mode (to compare with `openrts-net-dump --heads`) |
| `signals [text]` | the signals' names and how many stand under each |
| `stations [text]` | the stations of the route database's station routes, with how many routes each |
| `routes <station> [text]` | a station's routes: ID, name, from, to, flags, whether its way is laid |
| `next <train> [back]` | the station routes the train can take next, as "Собрать маршрут": from its last segment's end, else its head (back: the other way); ID, station, name, "[П]" and the track's length, main track, onto a wrong track, how far, set already and by whom; with `back` or `rear` when they need it; then those set already one after another ahead of the train |
| `segment <train> <route ID> [back] [hold] [rear] [priority N]` | a segment of the train's route, the station route by its ID (back: from its end; hold: the train's next segment waits; rear: the train runs it rear first): checked and queued, set when its turn comes ("Station routes" below) |
| `segment cancel <id>` | cancelled: the train's route goes back to its previous segment's end |
| `segments` | the queue: id, train, station route, state, junctions set |
| `junction <node> [branch] [lock\|unlock]` | thrown (refused while occupied or held by a route) or locked against players |
| `signal <item\|name>` | the signal's unit: its mode, aspect, whether the dispatcher picked it, its defaults, its heads' types; by name when only one signal has it |
| `signal <item\|name> <aspect>` | held at that aspect (manual, the dispatcher's: a route leaves it so), as the console's "set aspect" |
| `signal <item\|name> why` | the same and what is known of why it shows that: its mode, does the way past it lead on, is its block free, what the next signal shows ("Why a signal shows that") |
| `signal <item\|name> open\|auto\|close\|default` | open (its script runs until a train passes it), automatic block, closed (manual at STOP_AND_PROCEED, as unticking the console's "Открыт" / "Автоблокировка"), back to its defaults |
| `signal type <type> <manual\|open\|auto>` | every signal with a head of that sigcfg type, as the console's switch by type |
| `signal defaults` | every signal back to its defaults from the route database |
| `signal set-defaults` | every signal's defaults become its mode and aspect now (the console's "Задать как умолчания") |
| `signal type <type> normal on\|off` | the type shown as normal (its heads count for their signal's aspect; the console's "Отображать как поездной") |
| `signal save` | the defaults and the types shown as normal into the server's copy of the route database (`<data>/server/<route>/<file>.rtsdb`, the one before kept as `.bak`): the console's "Сохранить всё" for the signals; the server reads that copy first from then on |
| `couple <train> <train>` | the second joins the first where they stand end to end (the nearest ends within 50 m), as `rts_server.exe` couples a LOOSE train run into another: `0x460F` to everyone, the first's owner too |
| `runby <train> server\|client` | who runs it (docs/car-architecture.md, step 5 part 6): the server (its physics here, its DLLs in the 32-bit host beside the server, its places sent to everyone as an owner's openRTS sends them) or its player's client; for now a train no player has |
| `hand <train> <switch> <state>` | a switch of the cab of a train the server runs to a state (its DLL's CanSwitch / Switched) |
| `cut <train> <car>` | cut before car `car` (from 0): the cars from it on are a train of their own, kind and owner as the train's; `0x460E` to everyone, the owner too |
| `destination [<train>]` | the route's places where cars are loaded and unloaded, with their numbers; for a train where its cars go and the places that suit them (`cargo.md`, "Destinations") |
| `destination <train> [car <n>] <place>\|none\|auto` | the train's cars, or the one (from 1), sent to a place by its number, nowhere, or as the server chooses |
| `spawn` | the points where freight trains appear ("Points where trains appear"): how many of its trains each has, what holds it; the trains of all and their limit |
| `spawn add <node> <offset> <forward\|back> [name]` | a point put: its trains' front there, facing along the node or against it; its first train comes after 60 s |
| `spawn <point> now` | one train more, whatever the point keeps, and when it is switched off; what comes of it is in the journal |
| `spawn <point> on\|off\|remove` | its trains come by themselves or not; the point removed, its trains stay |
| `spawn <point> keep <trains>`, `every <s>` | so many of its trains on the track (1 to 20); how often it looks (10 s and more) |
| `spawn <point> consists <text>\|any`, `place <number>\|any` | the cars only from consists with the text in their name or folder; the cars only for one place of the route (its number in `destination`) |
| `spawn <point> name <text>`, `move <node> <offset> <forward\|back>` | its name; the point elsewhere |
| `despawn` | the points where TRAFFIC trains leave the map ("Points where trains leave"): the trains and cars gone by each, the cars sent there |
| `despawn add <node> <offset> [forward\|back] [name]` | a point put; with no way given its way out is towards the nearer end of the track |
| `despawn <exit> on\|off\|turn\|remove`, `name <text>`, `move <node> <offset> [forward\|back]` | trains leave there or not; its way out turned; the point removed, named, put elsewhere |
| `destination random [on\|off]` | a car just loaded or unloaded goes to any place that suits it or off the map, or (off) to the nearest place |
| `spawn limit <trains>` | the most trains of all the points together (10; 1 to 100) |
| `helper <nick> <train\|off>` | the player is the helper (помощник машиниста) on the train's cab, or no more (openRTS players: "Helpers" below) |
| `derail on\|off` | cars of the trains the server runs come off the rails (on by default) or never (`--no-derail`), from their next step; a car off the rails stays off |
| `threads [<n>\|auto]` | how many threads step the trains the server runs (`--tick-threads`), from their next step; alone: the number now |
| `ticks [reset]` | how long the steps of the trains the server runs took since the start or the last `reset`: the steps (each 0.05 s of the game), the trains in the last one, the threads, a step's mean and longest time in ms and of the mean its parts (the DLLs': what they are told and the exchanges with their hosts; the world's step: meetings, traffic, physics, switches), and the late ticks (a step more than 150 ms after the one before). `OPENRTS_SERVER_TICK_TRACE=<seconds>` in the environment writes the same into the journal so often and counts anew each time (`ticks` then shows what came since the last line) |
| `junction <id> <branch>` under a train | refused (2026-12-21): "junction N is under train …: a switch is not thrown under a train". The server checks every placed train over the junction, not only the track's occupancy, which missed trains nobody drives (standing cars, nobody's, ones the server runs) and let a dispatcher throw a switch under them; a player's hand throw is refused the same way, with a line in the journal |
| `kick <nick>`, `admit on\|off`, `quit` | |
| `oldversions on\|off` | openRTS and the АРМ older than this server let in, or not (those who log in from now on; as `--old-versions`) |

## The dispatcher's console (in the game)

The remote dispatcher (from 2026-11-21; hidden from 2026-11-09 until the
server was done, the user's call): the start menu's "Сетевая игра", "Войти
как: Диспетчер (пульт)", with the server's dispatcher password.

openRTS itself is the console (the user's choice, 2026-11-09):
`openrts_viewer --mp-connect host --mp-nick <nick> --mp-console
[--mp-password <text>]` (the start menu passes the password in
`OPENRTS_MP_PASSWORD`, off the command line and the log).
- **Who is let in** (`ServerOptions::consoles`, on; `dispatcher_password`):
  from the server's own computer (127.0.0.1) any nick, no password; from
  another one only with the dispatcher password set at the server (its
  window's start form or `--dispatcher-password`): a wrong or missing one
  gets `0x4707` (openRTS's own code), a server without a password `0x4702`.
  Until 2026-11-21 a nick given with `--dispatcher` let a console in from
  anywhere without a password; such nicks now only narrow who may (when
  given, the nick must be one of them as well). The password goes in
  plain text, as the whole protocol does.
- It logs in with `0x4500` (openRTS's own: the password, `u16` length and
  UTF-16 units with a zero, after the nick's zero; such a login may be 256
  bytes, a player's 64) and gets the world at once, no train needed.
- Track control is its map, open at the start. A junction thrown there or
  a signal's aspect chosen ("Показание …" in the signal's menu, or "by the
  script") goes to the server as a command. "Put a consist here" (dragged
  and turned as in single player) puts nothing on the console's own track:
  the consist goes to the server, which places it nobody's (STATIC) to be
  given to a player. A train's menu has "Jump to train", "Cancel the route"
  and "Remove train" (on the server); who drives it is the console
  window's. Picking a train on the map picks it in the window.
- **Setting a route on the server's map (2026-11-26):** a train's menu,
  "Set a route" (or "Edit the route" for one the map set) turns the map
  into a route mode, the panel greyed under what is asked: a right click on
  the track sets the end, then points to pass (or moves the end);
  on a junction, the branch to take (or any); anywhere, the order ("Train
  order", "Shunting order", "By the invitation signal", since 2026-12-03
  chosen first: the way shown is the order's), "Turn the direction" (from
  the rear), "Set the train order" (the shunting order, the reception by
  the invitation signal), or cancel (Esc too). The way it would take is
  drawn as it is asked (blue; white for shunting, pale blue by the
  invitation signal): the shortest way through the points by the chosen
  branches, whatever order they were marked in (since 2026-12-27: a point
  marked past a station, then one on its side track, had no way, or one of
  hundreds of km through a loop and back; the map numbers them as the way
  passes them, up to ten are put in order: `simulation::order_points`),
  never through another train's track
  (`GameServer::preview_route`), nothing set until confirmed. Confirmed
  (`set_requested_route`), its junctions are thrown and held till the rear
  passes them; a train order opens its manual signals facing the train; a
  shunting order holds them at RESTRICTING (the white where the type has
  it), each closed as the head passes it, and sets the train's signal
  mode SHUNT (an activity's SetSignalMode) till the route ends. A shunting
  signal closes as a train route's does, manual under its scripts (until
  2026-12-13 STOP held: on types that light nothing at STOP, "No", the
  signal went dark and the home signal before it, its script taking the
  next at STOP, showed the invitation aspect for a train route; testers).
  An aspect the dispatcher holds lights the head of the way set (by the
  heads' links); a train aspect that head has not, another way's head has,
  is the set head's nearest more restrictive one, the other way's head
  dark (2026-12-13: CLEAR_2 asked, the main track's head went green and
  the side track's set route dark); a shunting white still the first head
  that has it. Signals on the map and on the line profile (Ctrl+F4) share
  one palette (`trackmap::signal_aspect_colour`): red STOP, white
  RESTRICTING (it was yellow on the map), yellow the approaches, green the
  clears, grey a head that lights nothing (`simulation::head_dark`). The
  signal names' size (50-300 %) and white plates under them are in "Show"
  (`track_signal_name_size`, `track_signal_name_plates`; testers
  2026-12-12). The map's
  "Route for train N to here" goes round other trains too.
- **The way and why (2026-12-03):**
  - no way: the preview says why, as plainly as it can: which trains
    stand on the way (the way found when they are not avoided), the end
    behind the train ("Turn the direction"), the chosen branches not
    leading there, no track at all;
  - a way that setting would refuse now (a junction locked, on another
    train's route, under a train; another train's route coming the other
    way over its track) is drawn with the reason in amber: the preview runs
    the setting's checks (`Impl::leg_blocked`);
  - the way confirmed is the way shown: the window passes the way it
    shows, the server keeps the way each console was last shown for its
    request (`shown_ways`); another way now (a train moved between the look
    and the click, the shortest way went elsewhere) is refused, nothing set
    ("the way changed").
  - Every route (the map's, to a signal, a station route's segment) is
    refused while another train's route runs the other way over any stretch
    of its way ahead of that train's rear (`Impl::oncoming_route`): routes
    to the entry signals from both ends of a single-track stretch shared no
    junction and were both set. A route to a signal waits for it, as for a
    busy junction.
- **Approach locking (2026-12-03, as an ЭЦ's):** a cancel dropped a route
  at once, a train at speed in front of its signal, the signal red, its
  junctions free to throw under the train. Now a route given up closes its
  signals at once and keeps the junctions its train could still run onto
  3 minutes more (a shunting route 1 minute: the usual МРЦ / БМРЦ delays
  of the artificial release, from the textbooks, not checked against a
  standard here). Which it could run onto (2026-12-06; before, every
  junction not passed, the train within 1500 m of the first: a segment
  cancelled held all of its 40 km, a standing train's route laid anew held
  the ones under its rear, and the routes to and from its track waited 3
  minutes, testers): the ones ahead of its leading end within
  `stop_reach`, 10 m + its speed × 5 s (the driver's reaction) + its
  braking way at 0.4 m/s²; none while it stands (below 0.5 m/s). And
  (2026-12-10, testers: a train past the home signal of Ильичевск-1, its
  route laid anew through another track, a junction thrown just ahead of
  it) the ones between its leading end and the next train signal on its
  way, whatever its speed and however far: its own section, which it runs
  over whatever any signal shows, held till it passes them as an ЭЦ holds
  them (or the 3 minutes are up). No signal left on the way, `stop_reach`
  alone. The ones it has passed are not held: those under it stay
  occupied by its cars. A way without junctions (onto a single-track
  stretch) stays kept against oncoming routes unless the train can stop
  short of a signal of it ahead.

  By ЭЦ's rules (2026-12-10, testers; it replaces the above where a train
  signal stands ahead of the train on the way): a cancelled route is cut
  at its train signals. A train is "at" a signal when any of its cars is
  in the block section just before it (its approach; just that one
  section, whatever its length: the testers' choice for the simulator).
  The routes it is in or at (from its leading end through the route from
  the first signal ahead of it, to the next one) keep their junctions 3
  minutes (1 a shunting route), whatever its speed, standing or not,
  freed only behind its rear; the rest of the way keeps them 4 s (an ЭЦ
  releases a route with its approach free in 3-5 s). A route without a
  train likewise: a train at its start signal (going back from it to the
  signal before it), the route from it to the next signal 3 minutes, the
  rest 4 s; no train there, free at once. The console says "free in 4 s"
  for those.
  Meanwhile:
  - the junctions behind the train's rear are freed one by one, as a
    route's are; those ahead once it can stop short of them (it slowed or
    stopped: all at once when it stands); none left, the rest of the time
    goes;
  - another train's way may not pass them (its route to a signal waits),
    nor a route come the other way over the stretch; the dispatcher, the
    players and the server's own trains cannot throw them;
  - the train's own route laid again may run over them where they stand
    as it wants them, and holds those then (a cancel by mistake, set
    again; a route edited); one wanting them thrown is refused;
  - a route given up by a new one for the same train (an edit, a station
    route's next segment, the Legacy console's route by length) keeps the
    junctions the new one does not run over the same way;
  - a route the train approaches cannot have a junction thrown under it
    by a new one at all: "cancel the route" first. Within its section
    (above) neither: cancelled, those stay held too;
  - a new route for a train asked from the map (the console's "set the
    train route") first looks for a way over the junctions held ahead of
    it as they stand, the dispatcher's chosen branches kept; only when
    none leads there, the shortest way, which is refused if it wants one
    of them thrown (2026-12-10: the shortest way went through the other
    track of the station). Nor may it throw any junction of the train's
    route still set that the train has not passed, near or far, the
    train approaching or not: "cancel it first" (testers, by ЭЦ's rules:
    a junction in a set train or shunting route is not thrown, a train
    on it or not, till the route is cancelled; the cancel then holds
    what approach locking holds).
  
  Without a train placed on the server's track, or far from its route, a
  cancel frees everything at once as before. The delay runs while the game
  runs (not paused), in real seconds. A removed train's junctions are free
  at once. The window's train menu, the console and the server's answer
  say what is held and for how long; both maps draw the stretch still held
  in red (`GameServer::releasing_routes`, `openrts_console_releasing`
  `0x45E2`).
- **Occupied tracks, by the track sections (2026-12-03, as an ЭЦ's):** the
  way search stepped round other trains everywhere but the node a route
  ended on, and never looked at the node it started on: a train route could
  be laid onto cars standing on the track it received the train on, or
  through a train ahead on its own track. Now each way found is checked
  against the other trains' cars along it (`Impl::fit_to_occupancy`), cut
  into sections at the signals on it, either direction (where an ЭЦ's
  insulated joints part its track circuits); the section it ends in runs on
  past its end to the next signal or the end of that vector node:
  - a train route: no cars on the way nor in the rest of the section it
    ends in, else refused ("stands on the track it ends on: a shunting
    order, or a reception by the invitation signal");
  - a shunting order: cars only in the section it ends in; the way is cut
    5 m short of the first car (its signals RESTRICTING as before);
  - a reception by the invitation signal, its own order: the same way as a
    shunting order, its signals held at STOP_AND_PROCEED (RTS content's
    white invitation, `docs/reverse/multiplayer-protocol.md`), the train's
    signal mode left normal, each closed as the head passes it; its
    approach locking is a train route's (3 minutes). Since 2026-12-25
    (testers: the invitation was given at an additional entry signal,
    yellow, red, yellow, which has no light for it) the order is refused
    when a train signal it would hold has no white lens ("signal ЧД has
    no invitation light"): among the lamps of its mast's head types none
    is white and of a lens's size, no smaller than half the head's
    largest red, yellow, green or blue lamp, so a route indicator's
    small lamps are not taken for one (`simulation::invitation_lamps`).
    A head of white lamps alone standing apart from the mast, a signal
    of its own within 10 m along the track and facing the same way
    (the routes' `T_Head_I`), is the mast's lens too.
    So on the maps, in the console's `route <train> invite` and `route from
    invite` and over the wire; nothing is thrown or held, and the order
    does not wait. A signal's "Open by the invitation signal..." on both
    maps is grey there, "no invitation light" on its row. A signal that
    works by itself or holds an aspect the dispatcher pinned is not the
    order's to hold and is not asked;
  - cars in an earlier section: refused whatever the order ("train N stands
    on the way, M m ahead").

  A route to a signal (the console's `route`) takes the order as a word:
  `route <train> shunt <signal>...`, `route <train> invite <signal>...`;
  refused for cars, it waits for them to go, as for a busy junction. The
  in-game console's route line has the same three buttons. Over the wire
  the order is the flags of `console_route`'s request: 2 shunting, 8 by
  the invitation signal (an older server does not know it: a train order
  there). Without placed signals (the tests' track) the
  whole way is one section.
- **Routes without a train (2026-12-03, the ДСП console's step 4а, as an
  ЭЦ's):** every route was a train's, set from its head: a reception route
  could not be set before the train was near, nor one for a train the
  server does not know as a player's. Now a route may start at a signal:
  the window's map and the console's, a signal's menu, "Route from this
  signal (no train)", then the end, the points and branches, the order as
  a train's route; the console's `route from [shunt|invite] <start>
  <signal>...` by names (the shortest way from the places the start's name
  has); the in-game console's "Routes without a train" by names too.
  Since 2026-12-21 (testers: the kind was only in the route's banner, not
  found) a signal's menu on both maps starts it of its kind at once:
  "Open for a train route...", "Open for a shunting route...", "Open by
  the invitation signal..." (the banner still changes it). The signal's
  mode as RTS's console sets it is now named for what it does: "Open for
  one train, along the junctions as they stand" (till a train passes it;
  the console's `signal <item> open`).
  - Its way, junctions, signals and the other trains on it are a train
    route's (`GameServer::set_free_route`): its junctions thrown and held,
    its manual signals opened (a shunting one's RESTRICTING, by the
    invitation signal STOP_AND_PROCEED), cars on it by its order. A train
    standing over its start signal by up to 3 m takes it, not blocks it.
  - It is held under an id of its own (`free_route_base` + its number)
    with the trains' routes, so every check of theirs (junctions on a
    route, a route the other way, junction throws refused) holds it too;
    messages name it "route No. 1 (Н → 3) (no train)".
  - The first train whose cars come onto its way takes it (its end farther
    along leading): from then it runs as that train's route, the junctions
    freed behind its other end, a shunting one setting its signal mode
    SHUNT. It ends when the train has run through it, at once when the
    train is removed.
  - Cancelled (the map's track menu over it, "Cancel route No. N", or
    `route free <n> cancel`): taken, its train approaching it holds its
    junctions as a train route's; not taken yet, the train on its approach
    is found going back from its start signal along the junctions as they
    stand (`Impl::approaching_free`, one that cannot stop short of the
    signal, `stop_reach`), and its junctions stay held for that train 3
    minutes (1 a shunting one), till it has passed them, or till it is no
    longer found so (looked for once a second: it stopped short).
  - Both maps draw them by their order (green, white, pale blue) with their
    number at the start of what is still held; `route free` lists them.
    With the interlocking on the route its own routes are among them (those
    a ДСП set from his console, the automation's, one whose train has gone
    on; not the trains' ways, drawn as before), with the station's name for
    the number, 10000 and up; the cancel of one is the interlocking's
    (2026-12-26: a route set from the АРМ was on no dispatcher's map).
    The train it says is the one that runs it, else the one whose own route
    was laid over it: a segment queued for a route set from the АРМ takes it
    (2026-12-27; before, `route free` said "no train yet").
    Over the wire: `openrts_console_free_routes` `0x45E1` and the start in
    `console_route`'s flag 16 (`docs/net.md`).
- **The approach bell (2026-12-10, testers):** the console rings a bell
  of half a second as a train takes one of the two block sections right
  before a station: first the one ending at the signal in front of the
  home signal (the last automatic block signal), then the one ending at
  the home signal itself, whatever the home signal shows. A line in the
  console's log says which train, which home signal and which station.
  - The home signals are the units the route database marks with
    `UnitFlags` bit 0: on every installed route they are exactly the
    stations' Н, Ч, НД, ЧД, НК... (Kuban 56, Novokuznetsk 147); the
    signal in front of one must be automatic block (bit 4), so a stretch
    without block signals rings once, at the home signal.
  - The server sees it on its signals' step (`GameServer::ring_approaches`):
    a train's leading end passed a signal when the first NORMAL signal
    ahead of it is the one that was second. The same train at the same
    section rings once in 2 minutes (a train standing at a signal, its
    place jittering across it).
  - There are two sounds (2026-12-26, asked by the testers on 2026-12-09):
    a train on its way to the signal in front of the home signal is one ring
    of half a second; past it, on its way to the home signal, three short,
    lower rings. The console makes them (`viewer/src/console_bell.cpp`, an
    electric bell's hammer some 22 times a second); a mod's
    `SOUND/OPENRTS/CONSOLE/approach_bell.wav` and `approach_bell_home.wav`
    replace them. The console's
    "Log and commands" has it on or off (off by default since 2026-12-11,
    remembered; the notices below stay on).
    Over the wire: `openrts_console_approach` `0x45DC` (`docs/net.md`).
  - For every station (the default) or only for the stations ticked there
    (the route database's, "Tick all", "Untick all"; remembered): a
    dispatcher with half the map rang all the time (testers 2026-12-10).
    The log's line comes for every station whatever is ticked: what
    happens at the other end of the dispatcher's stretch stays seen.
  - Notices (testers 2026-12-10, with the bell or without it): a small
    one in the bottom right corner for each bell ("No. 2001: before the
    signal in front of home signal Краснодар-2, Ч"), 4 at most, each 15 s
    or till its cross. A click on one centres the map on the home signal
    and opens it (`TrackControl::show_signal`); the camera stays, the
    map's Ctrl+T takes it there. On or off by their own checkbox (on by
    default, remembered), for the same stations as the bell. The package
    carries the home signal's TDB item for it.
  - A radio call heard (2026-12-13; net.md, "The radio call") is a notice
    among them too, amber, 12 s: "Calling: Alice, train 2104"; a click
    centres the map on the caller's train (`TrackControl::show_train`).
    The server relays the calls (protocol 2's `radio_call`) by the voice's
    rules, the dispatcher's radio zone among them; its journal has each
    ("radio call: … heard by N").
- **The same on the console's map (2026-11-27):** a train's menu, "Set a
  route" (or "Edit the route" for a route it holds), the same route mode
  on the console's map: the request goes to the server, which answers with
  the way it would take (`console_route` `0x45ED` and
  `console_route_reply` `0x45EC`, openRTS's own: `net::ConsoleRouteAsk`,
  kind preview, set or fetch, the end, points to pass, junctions' branches,
  rear first, the order; the answer the way's spans of vector nodes, its
  junctions, the error or the result, a fetch's request to edit). The
  server previews (`GameServer::preview_route`), sets
  (`set_requested_route`) and gives back the request its map kept
  (`route_request`), as its own window does; asked again each second and
  when the request changes. Only for a console. What stops the way comes
  with it as a plate above the server's words (2026-12-12, asked by a
  dispatcher; the answer's flags bits 2-3): "ВРАЖДЕБНЫЙ МАРШРУТ" for a
  junction on another route or a route coming the other way, "ПУТЬ
  ЗАНЯТ" for a train on the way, on the track it ends on or on a
  junction. A shunting order or an invitation cut short of the cars on
  its track is set as before, said with the plate and "the track is
  occupied: the way stops 5 m short of train N's cars" (2026-12-13,
  testers: a route went onto the cars without a word).
- **A train's route from the map, as RTS's console sets it (Legacy):**
  pick the train, right-click the track, "Route for the selected train to
  here". The console finds the way from the train's head (or its rear,
  when the place is behind it) on its copy of the network, sends each
  junction to throw as `0x460A`, then the route's length as `0x4619`
  (train, metres, the flag 1 when laid from the rear), as RTS's console
  does (live capture 2026-11-05). The server lays that length from the
  head along the junctions as they stand, holds them, and sends the
  distance left (`0x4619`) to everyone, players too, every 0.5 s while it
  changes; `-1` when the train has run through it, or when the console
  cancels it (`0x4619` -1). The map draws the route green from the train's
  head. RTS's other way, the station routes of the route database, is the
  window's "Станционные маршруты" below.
- **RTS's own hand route** (2026-11-21): the picked train shows its line
  from the head (and, fainter, from the rear) along the junctions as they
  stand; the dispatcher throws them till the line runs where the train
  should go, then right-clicks it: "Конец маршрута здесь" sends that
  length (`0x4619`) and nothing else, as RTS's console. "Маршрут для
  выбранного поезда сюда" (the shortest way, with points to pass, marked in
  any order) stays.
- **Switches as RTS sets them** (2026-11-21): a switch stays where it was
  set. A player's train that runs through one (trailing, from the other
  branch) or leaves one behind (back to `MainRoute`, or the next train's
  reservation) sets it on its owner's computer, which sends `0x460A`; the
  server takes it as sent (not a junction the dispatcher locked, as
  `rts_server.exe` `0x40C52C`) and tells everyone else. The server sets
  those of its own trains (no player's) itself. A hand switch on foot is
  asked (`0x4642`) and refused when locked, reserved or occupied.
- The window "Пульт ДСП" (three tabs from 2026-11-29, testers: "the trains
  placed, dispatching to the fore"): the time and the pause above them;
  - **"Диспетчеризация"**: on the left the trains by number and name alone,
    their colour what they do (moves, stands, route set, route waits),
    in the order put on or, "Sort by the train's number" ticked
    (remembered; testers 2026-12-05), by number; on
    the right the picked one's route only: its queue, the routes it can
    take (the list as tall as the window), "Задать", the route to a signal
    and its cancel, a waiting route; every train's queue folded below;
  - **"Поезда и расстановка"**: the trains' table, the picked one's number,
    name, notes, driver, head and way, kind, removal; a new train; the
    placement generator (the `generate` command); the placements;
  - **"Сервер"**: the players and messages, "Погода" (2026-12-20: the
    weather, the dynamic weather, "Сила дождя и снега" and "Ветер" as the
    server window's "Время и погода" has them, sent as the `weather`,
    `precipitation` and `wind` commands; showing the server's), the
    signals, the log and the commands.
  What each holds:
  - the time, the pause, setting the time;
  - the trains (number, kind, driver, speed, route): picking one centres
    the map on it; give it to a player, take it back, remove it, set or
    cancel its route to a signal (литера);
  - "Станционные маршруты", as the server window's: the picked train, its
    queue with each segment's state and cancel, the routes it can take next
    (asked from the server every 3 s and when its queue changes: from the
    end of its last segment, else its head; "Направление" turns that way),
    main tracks first in green, onto a wrong track last in lilac, "[П]" and
    the track's length, how far; "держать следующий", the priority, "Задать"
    or a double click queues it (the `segment` line); every train's queue.
    Routes that stand set already as in the server window: in blue, first,
    a click queues them (a server before 2026-12-27 does not tell them: the
    list as it was). The picked route is not drawn on the map yet;
  - "Сигналы": every signal of a type (the route's types, read here) to
    manual / open / automatic block, shown as a train signal or not, back
    to the defaults, set as the defaults, the route database saved (on the
    server, into its folder): the `signal` lines;
  - the train picked: its number ("Задать номер"), its name and notes
    (several lines; "Сохранить название и заметки"), as RTS's console's
    train form: `0x461A` to the server, which sends them to everyone; the
    map shows "№ name" on the train and the notes when it is picked. A
    form being edited keeps what is typed; another dispatcher's change
    comes in where it is not (2026-11-21, the testers);
  - a new train: a consist (filtered) and a path, put on the track, with
    its number (empty: the lowest free), name, kind (STATIC, PLAYER,
    LOOSE, TRAFFIC) and state (Холодный, Включен, На ходу), STATIC and
    Холодный by default (2026-11-21, the organiser); the same on the map's
    "Put a consist here", and in the server window's "Новый поезд" and its
    map. `0x45F3` carries the name, kind and state after the cars (an older
    console's place has none: STATIC, cold). A TRAFFIC train is driven by
    the server ("Traffic"). After them, to a server of protocol v2
    revision 5 (2026-12-25), each car's loads: the consist's FreightAnim
    blocks that name a cargo (the kind or the object, the mass, the volume,
    the area, the place), by which the server loads the car as from a
    consist of its own (`cargo.md`, "Loaded from the start"), and the loads
    a placement kept for the car. An older server drops a place with
    anything after its notes, so to it the console sends the place as
    before, and the cars come empty; an older console's place has no
    loads;
  - a train's menu on the map (the console's and the server window's):
    "Номер и название", changed in place;
  - Track control in the console: the camera does not follow the trains
    put on the track (with none of its own it followed the first one, so
    each train put took the dispatcher to it), no car view (F3); "К себе"
    centres the map on the camera, Ctrl+T teleports to the cursor (the
    menu's "Телепорт сюда" stays);
  - the players (dispatcher, away, in the menu, playing; their trains):
    messages to one or everyone, dropping a player, taking new players or
    not;
  - the log: the commands sent and what the server answered; any server
    command typed.
- The packages are openRTS's own (no RTS program has them):
  - `0x45F0` console → server: a command line, as typed at the server
    (all but `quit`);
  - `0x45F1` the answer, what the server printed;
  - `0x45F3` console → server: a consist to put on the track, by its
    cars (each car's folder and file, engine or wagon, flipped, cold, the
    handbrake), its MaxVelocity, an optional number, and where: a path's
    start or the front of its first car at a node, an offset and a way.
    The consist is the dispatcher's own file; the server needs only the
    cars' files and makes them its train. A .con from anywhere on the
    dispatcher's computer too (the map's "Browse..."): read there, by its
    path (2026-11-21: until then "consist not found" for those, the game's
    folders only, the testers' freight consists among them). RTS's console does the same in
    its own packages (live capture 2026-11-05): `0x4607` with the cars'
    records, the server's id back in `0x4507`, then `0x4603` / `0x4606` to
    place it; the server will take that sequence too when
    `rts_server_DSP.exe` is let in;
  - `0x45F2` server → consoles, every second: the time, the pause,
    whether new players are taken, the users (id, nick, connected, playing,
    console, the camera's place, their trains) and the trains (id, number,
    kind, subtype, state, owner, the junctions their route holds, speed,
    standing, cars, the first car); since 2026-11-21 then the station
    routes' segments (id, train, the route's ID, station and name, from its
    end / holds the next / rear first, priority, state, junctions thrown of
    how many), which a reader without them stops before;
  - `0x45F8` console → server: what a train can take next (`u32` train,
    `u8` 1 the other way); `0x45F9` the answer (`net::ConsoleNext`): the
    train, the way, whether it is on the server's track, rear first, the
    segment it follows (id, name), then the routes (ID, from its end, main
    track, onto a wrong track, a platform, the track's length, how far,
    station, name), as `GameServer::next_routes` ranks them. Before it, when
    any of them stands set already, `0x45D7` `openrts_console_standing`
    (`docs/net.md`).
- A hand switch a player throws on foot (`track.md`) goes to the server
  as `0x4642`, as `rts1.exe` sends it; the server's answer is what
  stands. A player has no other way to throw a junction in a network
  game, as in RTS.
- A junction a player's train sets (a run-through, back to MainRoute
  behind its tail, `0x460A`) is not set, by the client nor by the server,
  under another train or in front of it as far as that train runs in 4 s
  (5 m standing, 150 m at most): the server sends the sender its state
  back (the switches of a hump, thrown between two cuts: only not under
  one, `docs/native-signalling-implementation.md`, "The hump"). Positions
  name a train's rear, and every computer lays the rest of it along its
  own junctions: a switch set back under another train ran it down the
  wrong track everywhere but on its owner's computer.
- Every junction is told again, 40 every 0.25 s round and round (3000 in
  under 20 s): a client that missed one has it back within seconds. A
  client lays another player's train again from its head when its tail
  is not where the junctions lead (not while it is derailed).

## Placements

Every train on the server's track, saved under a name and put back
(2026-11-21, the organiser): its cars (file, flipped, cold, handbrake,
chocks), the front of its first car (TDB node, offset, the way it faces),
its number, name, notes, kind (STATIC, PLAYER, TRAFFIC, LOOSE; a PLAYER
train comes back nobody's) and state. The file is the one the single
player and the dispatcher's console write too (docs/placements.md, "The
file"), in `<data>/server/<route>/placements/<name>.placement` on the
server and `placements/<route>/` in the user data folder of the
dispatcher's openRTS (the single player's placements of the route among
them: one a player sends is put there, or on the server, as it is). A
placement includes others (`include` lines): they are put with it.

- The server: `placement save <name>`, `placement load <name> [add]` (the
  trains on the track removed first, unless `add`; the included
  placements' trains with them), `placement list`, `placement get [name]`
  (its includes and every train, the included ones marked `from`; no
  name: the trains now), `placement include|exclude <name> <other>`,
  `placement delete <name>`, `placement clear` (every train removed),
  `placement upload <name> <part> <parts> <text>` (a console's file in
  parts: a console command's package holds 0x3C00 bytes; written whole when
  the last comes). The window's "Поезда" tab, "Расстановки": save every
  train, put (the trains now removed), add, delete; "Открыть: вложения,
  поезда" lists its includes (taken out, another added) and its trains
  with theirs (number, name, kind and state, cars and chocks, which
  placement), the picked put or saved as another placement (one train's
  out of a station's).
- The dispatcher's console, "Расстановки": save every train on the server
  or here; the server's placements listed, shown or kept here (as one of
  its own: the included trains in it, no includes); the ones kept here
  shown (with their includes' trains), saved on the server (uploaded, the
  trains on its track left as they are) or deleted; a placement shown
  lists its includes (taken out, another added: on the server by
  `placement include|exclude`) and its trains (number, name, kind and
  state, cars and chocks, which placement; the notes on hover), the ones
  picked put on the track (`console_place` each: its number, name, notes,
  kind, state, chocks, the place), every train on the track removed first
  if ticked, or saved as another placement here or on the server.

**A standing train put again** (2026-11-21): `move <train> <node>
<offset> <0|1>` (its front there, facing along the node with 1) and
`chocks <train> none|head|tail|both`; the window's train menu and the
dispatcher's Track control ("Переставить (на карте)": the preview of its
cars dragged and turned, then put; "Башмаки"). The server removes it and
places it anew with its number, names, notes, kind, state and cars (a new
id: RTS's clients see a train go and one come); refused where it does not
fit (then it is put back where it stood) and for a train a player has.
The chocks hold it on the server too (as RTS's PlaceDrag; a shoe's force is
`F = f q0`, 0.17 of the average load on the car's axle).

**The drivers' trains kept** (2026-11-21): a placement keeps whose each
train is (`owner <nick>`) and its own state (`state`: what its owner's
openRTS sends every 30 s as `0x45FB` `openrts_train_state`, the cars' air,
switches and flags and its DLLs' saved states, compressed, in parts).
Put back, a train with an owner waits for him: logging in under that
nick, he gets it at once (no dispatcher), and his openRTS puts its state
back into it (its DLLs' once they run). A player coming back while the
server runs gets his train and its state the same way. Put back: the cab
(handles, switches, the modules, the DLLs), the air and the cars' systems;
not where it stands, how it moves nor its chocks (2026-12-12, testers: a
player coming back found his train on the track it stood on minutes
before): those are the server's as they are now (`Train::restore_state`
`place`). A state of another number of cars (kept before a coupling or a
cut) is not put back at all, its DLLs' neither; at a coupling or a cut
the server forgets the state it kept and asks the owner's openRTS
(`openrts_state_ask`) for the new one at its next step. A placement and a
moved train keep the cars' loads too (`cargo`, 2026-12-12).

**Lifted off the track** (2026-12-12, the organiser): `lift <train>` takes
a train off the track, not for good: kept as a placement's train with
everything above (number, names, notes, kind, state, chocks, cars, their
loads, its player and his openRTS's state of it) in the route's
placements folder, `lifted/lifted.placement` (not a placement of the
list; a restart or a crash keeps it). A train an openRTS player has is
asked for its state at once (`0x45D9` `openrts_state_ask`, the train: his
openRTS sends `0x45FB` in the next frame, not in up to 30 s) and lifted as
it comes, at most 5 s later; rts1.exe's and nobody's trains at once. The
player loses the train meanwhile, as when it is taken back. `lifted`
lists them (key, number, name, cars, whose, when and by whom; the
dispatcher's nick, or the server); `lifted put <key>` puts one again where
it stood, or with `<node> <offset> <0|1>` there (its front, as `move`);
its player, in the game or later, gets it back with its state, as above.
Refused where it does not fit: it stays lifted. `lifted forget <key>`
deletes one for good. The consoles are told the list anew after each
change (`console_reply` "lifted:" and the file's text; `lifted get` asks
for it). In the game the dispatcher's console has them under "Поезда и
расстановка" ("Снятые с путей": put where it stood, delete) and on the
map: the train menu's "Снять с путей (с состоянием, чтобы поставить
снова)", a track's "Поставить сюда снятый поезд" (the preview, as a moved
train); the server window's train menu and its Placements tab the same.
A train the server drives (traffic) keeps the state it had: its DLLs run
on no player's openRTS.

**The autosave**: every train on the track saved as the placement
`autosave` every 2 minutes (`--autosave <minutes>`, 0 never) and when the
server stops; none on the track, the last one is kept. At the start the
last run's is kept as `autosave-previous`: after a crash or a restart
"Put" it (or `--command "placement load autosave-previous"`) and the
trains stand as they stood. Written whole, then put in place of the old
file: a crash while saving leaves the last one.

**The placement generator** (2026-11-29, testers): `generate [n]
[any|passenger|freight|engines] [mass A-B] [length A-B] [at <text>]
[nodepots] [anyline] [noengine] [seed N]`, the window's "Поезда" tab
"Генератор расстановки" and the dispatcher's console ("Поезда и
расстановка") put n trains (10) made from the installation's consists by
the rules, one a track, at random, numbered from the lowest free; then
`placement save <name>` keeps it as any placement.
- The consists: `TRAINS/CONSISTS_RTS`, `CONSISTS` and the folders under
  them (the MDD build keeps its freight trains in "Грузовые поезда
  РЖД/..."), those whose cars are installed; within the mass (t) and the
  length (m) asked (0: no bound). Their summary is read on a thread of its
  own from the server's start (the MDD build's 2800 consists take some 12
  s): until then `generate` answers that they are still being read. Kinds:
  passenger (a passenger car, or a multiple unit), freight (a freight car,
  no passenger one), engines (an engine alone: up to 4 sections, 70 m).
  A multiple unit: its cars all engines (RTS's ЭР9 and ЭД9М trailers are
  engines too) and not an engine alone.
- The places: the route database's station tracks (as the ЭК's, the
  longest stretch on one node) and the TDB's named sidings whose two ends
  lie on one node ("Павловск-I ТЧэ п.52"; not САУТ's "%…"); `at` keeps
  those whose station or siding name has the text. By the name (unless
  `nodepots`): a depot's track ("депо", "ТЧ…", "ПТОЛ") the engines alone;
  a stabling one ("отстой") engines, multiple units or passenger cars,
  "отстой лок" engines, "МВПС" / "ДМВ" multiple units.
- The line (unless `anyline`): an electric engine only where the line
  over the place's middle is live and of a kind it works on (its
  WorksOnLineVoltages: DC under DC, AC under AC); a siding named "[Н/Э]"
  has no wire whatever the line's data say; a diesel anywhere.
- A rake (no engine: the MDD build's freight and mail trains) on a station
  track gets an engine at its head (unless `noengine`): an engine alone of
  50 t and more (not a draisine) that works under the line there and
  leaves the train room; on a stabling track the rake stands alone.
- What it tells: a line a train (what, where, t, m, the line over it,
  depot / stabling), how many consists and places fit.

Checked: `openrts.content.server_kuban` saves Kuban's train named and
numbered, clears the track, puts it back (number, name, notes, kind,
state, cars, its place within 0.5 m) and reads the file as a console
does; puts it again with chocks under both ends (in its records, 0x100
and 0x200) and 60 m further (its number, notes and chocks kept), refuses
a place off the track (the train kept); a placement including it (and
not itself) puts it, `placement get` marks it `from`; an upload of 41
trains in several parts written as sent; the autosave and the last run's
kept. `openrts.server` reads the single player's older file, writes and
reads the new fields, resolves includes (a loop, a missing one) and the
upload's lines back to the text. The generator: on Kuban 8 trains within
50-700 t and 10-250 m, none electric where no line hangs, the placement
saved, cleared and loaded back; on Pavlovsk the "ТЧэ" sidings got engines
alone (diesels on the "[Н/Э]" ones), "отстой лок" engines, "МВПС" / "ДМВ"
multiple units, every electric one under the AC line.

## What it does

**Login** (`rts_server.exe` `0x4436C8`):
- the first package fixes the kind: `0x4600` is a player, `0x4500` a
  console (refused with `0x4702` for now), anything else `0x4704`;
- protocol 101, else `0x4705`; a nickname of 1..15 characters;
- the same nickname again takes the user over: the old connection is
  closed, its trains stay theirs (as the RTS server's reconnect);
- the reply: `0x4600`, 101, "Маршрут: <RouteID>\r\nСезон: <season>", the
  season and weather, the RouteID in lower case, and the four counts
  `rts1.exe` checks against its own route (TDB nodes, track items,
  substations, electrosections: `reverse/multiplayer.md`, "Login"). Kuban
  gives 1653, 4074, 3, 3, as `rts_server.exe` did;
- then a `0x4601` for each train the user owns: the menu waits for one.

**The startup data** (`0x4608`): only for a user with a train or one who
played before, else `0x4703` (a code alone, as RTS). The snapshot, in the
live server's order (`net::write_snapshot`):
- the root, the time;
- every junction (index = TDB node − 1, the branch, the lock);
- every signal head (its TDB item, the aspect, the draw state, mode 1 or 0
  when the dispatcher holds it, the speed);
- the trains: `0x4607`, `0x4603`, the name, `0x4606`, cargo, derailment,
  `0x4601` for the user's own;
- the other players' places (`0x462D`, 32-byte names), the pause;
- `0x4608`.

The line goes out as the dispatcher set it (`0x4646` for each substation
set, `0x4647` for each electrosection; the rest is the route's own, which
every client loads): see "The line" below. The track retarders as the
dispatchers set them follow the trains (`0x464B` for each point set): see
"Track retarders".

**In play**, by `rts_server.exe`'s rules:
- `0x4603` of a PLAYER train from any sender (RTS checks no owner) is kept
  and relayed to everyone else; `0x4606` too, with the train's place;
- `0x4617`, `0x4639`, `0x463A`, `0x463C`, `0x463D` (lights, sounds, looks)
  go to players within 3 km of the train. A player's place is its camera's
  (`0x462D`), not its train's. openRTS: for 15 s after a player asked the
  owner for the train's look (`0x4623` mode 2, forwarded to the owner), the
  answer reaches them wherever their camera is: a client asks when it loads
  the train, its camera may still be kilometres off then (where it
  started), and the answer was lost;
- `0x461B`, `0x461D`, `0x463F`, `0x4640` are relayed; `0x461C`, `0x4636`
  are relayed and kept; `0x4641` makes a STATIC train LOOSE;
- `0x462D` is kept and relayed with the user's id in front and the name
  after, 84 bytes of it (the live capture);
- dropped, as from RTS players: `0x4602`, `0x4605`..`0x4607`, `0x4613`,
  `0x461A`, the electrification from players. `0x4649` (a player's trains'
  load) is kept for the dispatcher and relayed to the consoles.
- Flooding (over 5 000 packages or 2 500 sound packages in 5 s): `0x4706`
  and the user is dropped.
- When a player leaves, their moving trains are announced as standing.

**Routes.** Station routes of the route database (the console's
"Сборка маршрута поезда", `0x450B`) are not read yet: `route` runs to
named signals instead, which is what a station route joins. Both it and
the console's hand route send the distance left (`0x4619`) as
rts_server.exe does; RTS clients have no case for it, openRTS's consoles
draw it.

**Junctions and signals** are the server's:
- A player's `0x460A` / `0x4642` / `0x4609` is carried out on the
  server's network and sent to everyone. A locked junction or one a train
  stands on is refused, and the sender gets its state back.
- The signals are run as `rts_server.exe` runs them ("Signals" below), every
  0.05 s, with every train on the server's network. A head that changes
  goes out as `0x460C`.

**Signals** (`simulation::SignalSystem::set_dispatched`; how RTS does it:
`reverse/dispatcher.md`, "Signal modes on the server"):
- The server's signal units are `rts_server.exe`'s signal objects: the TDB
  signal items at one place of a vector node facing one way, in its
  table's order (the route database's `SignalUnit`s are in that order).
- Each has a mode: **manual** (its heads hold what they were given and run
  no script), **open** (they run until a train's leading end has passed
  the signal, then it is manual again: mostly STOP; openRTS waits until the
  head is 5 m and one second of run past it, since the server knows players'
  trains late, as of 0.52.0), **automatic block** (they
  always run). A running head sees `enabled` = the mode and the units ahead
  as the junctions stand (renewed when one is thrown), so a block signal
  shows the next one's aspect. Trains' chains and free-running heads, the
  game's way, are not used.
- At the load every unit is manual and runs once with `enabled` 0, then
  the route database (`<RouteID>.rtsdb`) gives its defaults: `UnitFlags`
  bit 2 open, else bit 4 automatic block, else manual, and the unit runs
  once. A manual one is not held at its `DefaultAspect` (`rts_server.exe`
  holds it on the console's selected signal, none at the load): it shows
  what its scripts give with `enabled` 0 — on Kuban mostly
  STOP_AND_PROCEED, red, as the live capture's first snapshot; held at
  STOP its `-also` heads would be dark ("No"). Kuban (2026-11 build): 1405
  units, 503 automatic block, 902 manual; with no train its block signals
  show CLEAR_2 389, APPROACH_1 40, APPROACH_3 14, RESTRICTING 44,
  STOP_AND_PROCEED 16. So the stations' home, exit and shunting signals
  stand red until the dispatcher opens them or sets a route; the line's
  block signals work by themselves. "Restore the defaults" does the same.
  A `SignalUnit` finds its unit as `rts_server.exe` finds it (its own
  index first, then by its first head's place, which for a signal facing
  the other way at a shared place is moved 20 m: `reverse/dispatcher.md`),
  so every one is used and the modes are the file's.
- A route (`route`, the console's `0x4619`) opens its manual signals facing
  the train, but not those whose aspect the dispatcher picked; its end or
  cancellation closes the ones still open. With the interlocking on the
  route (`--signalling-route`) a route's signal so held stays as picked in
  the game while the interlocking and the АРМ show it open; the journal
  says so with the command that releases it (`signal <item> close`), and
  once released it opens.
- **A repeater follows its signal (2026-12-25).** A manual unit with no
  train or shunting head (a repeater, a distance signal) is run on with
  `enabled` 0 whenever the signal ahead of it changes or a junction is
  thrown, unless an aspect is held on it (the console's "close", an aspect
  set by hand). Its script does not read `enabled` and gives what the next
  train signal shows; run once at its closing, it kept that. A train's
  head closed the repeater while the exit signal was still open, the route
  ended, the exit went red and its repeater stayed green (testers
  2026-12-12, Uspensk's Богурово, a train received on track 1). So a
  repeater also lights when the dispatcher opens its signal alone. Here
  openRTS leaves `rts_server.exe`'s way, which runs no manual unit; a
  manual train signal still holds what its one run gave.
- **A closed shunting signal is never white (2026-12-26).** The scripts of
  the white and blue ones (`T_Small_WBW`, `T_Head_WBW`, `T_Tunnel_WB` and
  their like) do not read `enabled`: they give RESTRICTING, the white,
  wherever the switches lead to a signal at red. So on Kuban such a signal
  lit by itself with the switches thrown and stayed white after its route
  was cancelled (testers). A manual unit whose lenses make it a shunting
  signal (a white one with a red or a blue, no yellow or green) now shows
  its closing aspect there: STOP_AND_PROCEED, or STOP where the type has no
  other. Held white by a route or a dispatcher, or open, it is as before.
  `rts_server.exe` shows what the script gave at the one run.
- **The shunting white goes to a white lens (2026-12-26).** RESTRICTING held
  on a mast of several heads lights the one of the way the switches are set
  (below, the heads' links), but first of those that draw it by a white
  lens, when the mast has one. Some of Kuban's exit heads have an aspect
  RESTRICTING named "White" that lights their red lens, and one of them was
  picked: the console said white, the mast was red (testers).
- `0x460C`'s field `+96` is the head's `enabled`, so it carries the unit's
  mode (0 manual, 1 open, 2 automatic block), as the RTS server sends it.
- **Consoles** (Legacy, `0x4500`; taken when `ServerOptions::consoles` is
  on, as the session has it since 2026-11-21): after the world a console gets every unit's `0x4618` (unit index,
  aspect, mode, the dispatcher's flag), then each unit whose aspect, mode
  or flag changes. A console's `0x4618` sets the unit: mode 1 or 2 that
  mode, mode 0 manual at the aspect given (the dispatcher's when its flag
  is set); a unit the server has not is answered with an error.
- **Types shown as normal** (`SignalTypeShownAsNormal` in the route
  database, `signal type <type> normal on|off`): their heads count for
  their unit's aspect besides those of its lowest function, at the step's
  runs.
- **Defaults**: `signal set-defaults` takes every unit's mode and aspect
  as its defaults; `signal save` writes them into the server's copy of
  the route database: the file as RTS's "save all" writes it (every unit
  in order with its Position, NumSigItems, Name, UnitFlags with bits 2 and
  4 from its default and the others as they were, DefaultAspect; the types
  after the header), the rest of the file (route points, routes, paths) as
  it was. A unit has one name, as RTS writes it: on Kuban 901 names became
  896 (a few units the old database named twice). The installation's file
  is not touched; copying the saved one there gives `rts_server.exe` the
  same defaults.
- The station routes: below.

**Station routes** (`simulation::StationRoutes`, the server's until
2026-12-04, now the КЛУБ's map's too; `GameServer::add_segment`;
how RTS does it: `reverse/dispatcher.md`, "Station routes and segments"):
- At the load the route database's route points are put on the track
  (within 3 m) and each station route's path is laid from its start point
  to its end point through the junctions it lists, in order and at their
  branches, and back; a route onto a station track runs on to its far
  point (by the exit signal ahead, the guide's "точка окончания маршрута").
  Kuban: 182 points (all on the track), 828 routes, 828 paths, every one
  laid both ways.
- What a train can take next (`StationRoutes::available`,
  `GameServer::next_from`): from its last segment's end (else its head,
  and the point it stands at within 300 m back) the way chosen, through
  junctions any way, to the first route point on each way; the routes
  starting there that way. An exit with nothing that way and a point
  nothing starts from are passed, so after a route onto a stretch come the
  next station's (Kuban from Краснодар-1's track 4: Краснодар-2,
  Витаминкомбинат, Титаровка). One-way routes only from their start.
- A train's route is a chain of segments, each a station route (from its
  start, or from its end). A segment is checked when it comes (the train;
  no oncoming train's route waiting at the far end of the stretch its end
  leads onto; a way on from the train's previous segment's end) and queued
  by its priority.
- Each step sets those whose turn it is (the train's previous segment set
  and not holding the next): an end onto a stretch waits for an oncoming
  route there or a train coming this way on it; a point to start from waits
  for another driven train between; then its junctions must be free (none
  locked or held for another train's route, with the checks on no other
  train on the track between them). They are thrown, the train's route is
  laid from its head to the segment's end (held, its manual signals open,
  `0x4619`): state 1. A route with flag 8 may be set part of the way
  (state 2). The train on it: 3; past it: 4, and it goes at the next step.
  A junction of it thrown elsewhere while the train's route holds it sends
  it back to waiting.
- **A segment onto a stretch whose signals that way only a route opens**
  (2026-12-21, testers: Novokuznetsk, Тальжино — Томусинская, track 2 run
  the wrong way): the train's route goes on over the stretch to its far
  end, the next route point beyond (the next station's, before its home
  signal), as a dispatcher's hand route to the next station's entry does;
  the stretch's block signals open, the next station's home signal stays
  shut for its own route. So after the stretch's direction is turned for
  the train its block works as the right way's and the cab gets its codes
  over the free stretch. Before, the route ended at the station's exit and
  the stretch's signals stood at STOP_AND_PROCEED (no codes) till the next
  station's reception was set too, which "sometimes" was: not yet queued,
  held back by "hold the next", or waiting at that station. Which stretches:
  a segment's end point "leads onto a stretch" and a train signal on the
  stretch faces the train with its unit manual. Novokuznetsk's route
  database leaves the wrong way's signals manual (behind 27 of its 36 exits
  onto a wrong track, and behind one exit not marked so), the right way's
  automatic block: those
  routes end at the exit as before, and so does every one on Kuban (its
  stretches automatic block both ways). Not laid that far (the junctions on
  the stretch set elsewhere, over 50 km ahead), the route ends at the
  segment's end as before; a cancelled next segment lays it again so.
  Not with the interlocking on the route (`--signalling-route`), which
  receives such a train itself (below).
- Cancelled: the train's route goes (laid again to its previous segment's
  end when that one is set).
- **Why it waits (2026-12-05).** A segment waiting, or set part of the
  way, says why: its turn after segment N; segment N before it holds it;
  an oncoming train's segment or a train coming on the stretch beyond its
  end; a train between the train and the route's start; a junction locked
  by the dispatcher, on another train's route, or held so many seconds
  more by a route given up as its train approached; a train between two
  junctions; the train's route that cannot be laid. Something in its way
  goes to the log once per reason ("segment 12 (train 25) waits: …"; a
  junction of it thrown elsewhere too), and the consoles show the reason
  under the segment (orange; its turn not come yet, grey), with the train
  orange in the dispatching list; the server window's lists and
  `segments` show it too. Before it, segments waited without a word, their
  junctions held by routes given up, and the dispatchers took it for the
  signalling broken (the evening of 2026-12-05).
- Consoles get `0x450B` when a segment is queued and in their world,
  `0x450E` with each change of its state, `0x450D` when it goes; a
  console's `0x450B` (checked by its station and its start point's tile)
  and `0x450D` are answered with `0x450C`.

**The server's trains.** Each train has a copy on the server's network
(`simulation::Train`): its cars from the consist's files, placed where the
last `0x4603` says and moved on at that speed for up to 5 s, as `rts1.exe`
extrapolates. They occupy the track for the signals and the junctions, and
make couplings and cuts exact:
- `0x460F` (A took B in): B's owner, if another player, first gets
  `0x4601` "not yours"; then the others get `0x460F`, B's owner `0x4610`
  (B → A) and everyone the merged train's `0x4603`, as the live capture
  showed. A second coupling naming a train gone does nothing;
- a new train's cars get uids no other train's cars have (2026-12-12): a
  uid is the number << 18 | the car's index, numbers repeat (placements'
  own, numbers given again), and the clients know a car by its uid at
  couplings, cuts, seats and the pusher's ends; the index moves on by
  blocks of 1024 (its low 10 bits, which the clients show, stay). Two
  trains of one number lost cars at a coupling and were drawn a train's
  length off;
- `0x460E` (a cut): the part gets the lowest free id, keeps the kind, owner,
  number and state; the sender gets `0x4610` (its local id → the server's),
  the others `0x460E` with the new id and the part's `0x4603`, then (since
  2026-12-07, openRTS's own) the train's own `0x4603` where the server
  knows it: openRTS drops its view of both parts at a cut and waits for
  their places, and the cars left could be given back to another player
  (net.md, the handover).
- Standing trains grow cold as on RTS's server: `0x4605` "Включен" 480 s
  after they stopped, "Холодный" 1 200 s after.

**Time** runs at 1×; `0x460D` goes out every 300 s (as `rts_server.exe`)
and when the dispatcher sets it.

## Categories and the kept state (2026-12-21)

- **A train's category** (0 "Прочий", 1 "Пассажирский", 2 "Грузовой":
  the speed limits it obeys; testers: a locomotive coupled to passenger
  cars kept the freight limits): its number decides when it is in a range
  of one kind (2001–2998 freight; 301–698 and 6001–6998 passenger), else
  its cars (a passenger car makes it passenger, else a freight car
  freight, else other). It is worked out again when the train is made,
  coupled, cut and numbered anew, and goes to everyone as `0x4605` (the
  clients take it as at the train's making, older openRTS too). The
  dispatcher sets it by hand (`category`, the window's train menu
  "Category: …" and its "Trains" tab, the in-game console's train menu
  and its "Trains and placement" tab): it stays so over couplings, cuts
  and new numbers till "By its number and cars". The server's own run of
  a train obeys its category too (before, every train it ran obeyed the
  freight limits). The driver sees it under the limit ("limits for a
  passenger train").
- **Its kept state reset** (testers: a locomotive whose battery ran flat
  came back flat; only putting it again helped): `resetstate`, the
  window's train menu "Reset its state" (cold, everything off; switched on,
  standing; running) and its "Trains" tab, the in-game console's train
  menu and tab. What the server kept of it (`0x45FB`, its parts) goes, and
  its next driver's openRTS starts it as a train just put down in that
  state; its number, cars and place stay. A train the server runs is put
  again in place and run anew (its DLLs' memory goes with the run). A
  train a player has is refused: take it back first. States kept on the
  player's own computer are still offered when it is taken (the window
  "Saved states of this train" says it is as the server gave it; "No, keep
  it as the server gave it").

## The line (2026-11-29)

RTS's console "Электроснабжение" on openRTS's server: the route's
substations and electrosections (`.electrotype`, `.electrodb`, loaded as
the clients load them, `simulation::Electrification`).
- **Seen:** each substation, its supply type, on or off, its voltage and
  what the trains draw from it by phase, MW and A (the players' `0x4649`
  of the last 5 s; `rts1.exe` and openRTS send them every 2 s); each
  electrosection, the supply type it gives now and its sources. The
  server window's tab "Электроснабжение", with the line on the map in its
  supply types' colours (grey: no voltage); the console's `power [text]`.
- **Set:** a substation on or off and its voltage (`substation <id>
  on|off|voltage <V|file>`); an electrosection fed from one of its
  sources, as the route has it, or off (`section <id> source <n|own|off>`).
  At a station of two kinds of current (Pavlovsk_RTS's "ИЦВЖТ": ТПС ИЦВЖТ
  3 kV DC or ТПС Чудово 25 kV AC) the source is the section's kind of
  current. Each change goes to every player and console at once
  (`0x4646`, `0x4647`, as `rts_server.exe` sends them; the clients' line
  takes them), and into the snapshot of those who join later.
- **The current by the route** (2026-12-18): a route laid for a train
  gives the pieces of track it runs over at a station of two kinds of
  current its engines' current, till a route of a train on the other one
  (`electrification.md`, "Docking stations"); each change goes out as
  `0x4645` and into the snapshot, and the journal says how many pieces.
  Every route does so (2026-12-21): by signals, a station route's
  segment and a route along the junctions as they stand (before, only
  routes by signals did, and a station route left the track on the
  current an earlier train had given it).
- **A section switched by hand wins** (2026-12-21, testers): the pieces
  of track of a section a route had switched take the section's source
  again when the dispatcher switches that section (the window, the
  console's `section`, the Electrification panel in the game); `0x4645`
  with source -1 to everyone, out of the snapshot; the journal says how
  many. The next route over them gives them its train's current again.
  The last thing done wins: before, the routes' current stayed over any
  switch, and the dispatcher could not change a docking station's track.
  The maps (the window's and the console's in the game) draw the current
  a piece carries, a route's too (a little wider line), and read it again
  every second.
- **The dispatcher's console in the game** (`--mp-console`): Track control's
  Electrification panel switches a section's source and the substations
  through the server (its commands), and shows the loads the server
  relays.

## Track retarders (2026-12-08)

The hump's retarders (`track.md`, "Track retarders") run on the server as
on a client: its trains feel them, the dispatchers set them.
- **Seen:** the server window's tab "Вагонные замедлители" (each one's
  points with their setting and force, "Показать" on the map) and the map
  (violet bars across the track, the deeper the harder); the console's
  `retarders [text]`.
- **Set:** dragging a bar up or down on the window's map, a slider in the
  tab, `retarder <id> <point|all> <percent>` at the console, or a
  dispatcher's console in the game (`0x464B`, as `rts1.exe` sends it; the
  server takes it from consoles only). Each change goes to every player and
  console at once (`0x464B`) and into the snapshot of those who join later
  (after the trains, as `rts_server.exe`). The log has a line for each
  point once its drag settles.
- **At a hump with a duty officer's console** (2026-12-31;
  `native-signalling-implementation.md`, "The hump"): the ДСПГ raises them by
  position and lets them go; the server sets them through the same settings,
  so every game sees them. A raised one brakes less when the hump's air is
  low. What the dispatchers set by hand stays until that position is next
  raised or let go.

## A hump yard (2026-12-31)

With the native signalling (`--signalling-route`) a server humps cars at a
station with a hump: `openrts-arm --connect host:port --seat hump:<station>`
is the hump duty officer's seat (ДСПГ), beside the station's ДСП. He is given
the train on an approach track, makes the sorting list, opens the hump signal,
and the train's driver pushes: a player, or the server with a TRAFFIC train. That
one goes by the hump signal, at the speed of its light (3, 5 or 7 km/h) unless
`traffic <train> speed` says another, and «Стоп» stops it at once. The cuts are uncoupled by the shunter in the
game or by the server, and roll by themselves: the server runs them with the
same model as every car, and the retarders brake them. Which stations have a
hump and how it works: `native-signalling-implementation.md`, "The hump".

## Traffic (2026-12-09)

A TRAFFIC train is driven by the server itself with the same `simulation`
code as Track control's traffic in the viewer (`traffic.md`), worked as
RTS's ДСП works a traffic train:

- **Which:** a train of kind TRAFFIC that nobody drives, on the track.
  Made TRAFFIC (the console's `kind`, the window's "Kind", the dispatcher's
  console in the game, a placement, `0x45F3`), a player's train is taken
  back first and one the server ran as a player's stops being run so.
  Given another kind or to a player, it stands where it is, at once.
- **Its way:** one body without a path: the way the junctions lie when it
  gets to them, head first or rear first (its head as `head` has it).
  "Change direction" makes it go the other way next; told on the move, it
  brakes to a stand first. It stands till it is told to go; a train put
  down "На ходу" goes at once.
- **Where it stops:** by the signals (a signal at danger, the signals'
  speeds), the route's speed limits and posts, the curves; 10 m short of
  the track's end and of a train standing ahead; at the end of a route by
  signals set for it (its own, or a free route it is bound to, "Routes");
  when told to stop. It holds while its chocks are on or a handbrake is
  applied.
- **Its speed:** its top speed and its rates up and down (`0x4508` from
  RTS's ДСП, `traffic speed`, the window's form); 0 is its own: its cars'
  as for Track control's traffic, under the route's limit. The players get
  the speed (`0x4508`) as RTS's server sends it.
- **Coupling** (`0x4509`, `traffic couple on`): it creeps up to the cars
  standing on its way (nobody's, not a player's nor the server's) and takes
  them in, going on with them; off, it stops 10 m short.
- **The players see it:** its place (`0x4603`) every 0.5 s while it moves
  (1.5 s standing), and openRTS players its motion (`0x45EE`) as for the
  trains the server runs.
- **They hear it** as a traffic train (2026-12-10, testers). Its engines
  go by the seeming throttle, which each client works out from the
  acceleration in those positions. Before, only its wheels were heard
  (`net.md`, "Remote sound").
- **Worked from:** RTS's ДСП (`0x4505` go / stop, `0x4506` the way,
  `0x4508` the speed, `0x4509` coupling, as `rts_server.exe` takes them;
  each goes to the other consoles), the console's `traffic`, the server
  window (the train menu on the map and the "Trains" tab: "Start moving" /
  "Stop it", "Change direction", "Couple to cars standing on its way", the
  speed), openRTS's dispatcher's console in the game (its train panel; the
  state comes in `0x45E7`).
- **Uncoupling, from the menus too** (2026-12-09; any train, TRAFFIC
  among them): "Uncouple cars" in the train menu on the server window's
  map lists the couplings by their cars ("between cars 2 and 3: VL10k |
  gondola"). The "Trains" tab and the train panel of openRTS's
  dispatcher's console in the game have a list of them and an
  "Uncouple" button. Each does the console's `cut`: the cars after the
  coupling become a train of their own, of the same kind and owner, and a
  TRAFFIC one stands till it is told to go. The window names the cars by
  their files (`GameServer::car_names`). The console in the game names
  them as it draws the train, and by numbers when it draws it with other
  cars.
- **Not yet:** a scenario's traffic on the server (its paths, platform
  stops, timetables; step 7); a TRAFFIC train drives no DLLs (a body moved
  by the server, as Track control's traffic).

## Points where trains appear (2026-12-25)

The server's host puts points on the track; at each, freight trains appear
by themselves or by his word, made of what is installed. Without a point
nothing appears: there are none until he puts one.

- **A point:** a place of the track and a way (the front of its trains
  stands there), a name, on or off, how many trains it keeps (1), how often
  it looks (60 s), which consists the cars are from (any) and for which
  place of the route (any). Put on the window's map or by `spawn add`,
  changed in the "Появление поездов" tab or by `spawn`. Its first look is a
  whole interval after it is put, moved, or the server starts.
- **Kept** in `<data>/server/<route>/spawn_points.json5`, written at every
  change. A file that does not read is put aside as
  `spawn_points.json5.broken`, the journal says so, the server runs on
  without points. A point off the route's track is left out and counted.
- **The cars** (`server/src/freight_maker.cpp`): of the installed freight
  consists, one chosen at random; of its cars only those some industry of
  the route works (`cargo.md`, "Destinations") and the track leads to from
  the point. Consists with five such cars or more come first. Each car goes
  to the place that suits it best, of equal ones to where fewer cars go
  already, then to the nearer one; it has that destination in the step the
  train appears.
- **The engine:** of the installed consists of engines alone, all of one
  kind (50 t or more, not a passenger one). An electric one only where it
  runs on every current along the way to where most of the cars go, and
  the wire hangs where the train stands and on that way, but for gaps up to 300 m and
  the last 3 km; on a route whose line gives no current by its files, any
  electric one; else a diesel. It pulls the cars loaded (2.5 of its own
  mass where a car's file gives no limit): 11 N a kN of the train within
  its force and a quarter of its weight, 500 W a tonne. Not
  more than 2.5 times stronger than the weakest that does, one of up to
  121 km/h before a faster one. Where the engine or the track (10 m to
  spare) takes fewer cars, the rest are left out.
- **Where a train is put** (`GameServer::check_place`): whole on the
  track, neither over nor within 50 m of a junction that is locked, on a
  route or lies for another track, 50 m from standing trains, 300 m and a minute's way from running ones, on nobody's
  route, a train's, a free one or the interlocking's. Taken: the point
  waits for its next look and says what is in the way.
- **The train** is STATIC and nobody's: it stands and waits for a driver,
  who takes it as any other. Its number is the first free one of
  2001–2998, even or odd by the direction as the signals ahead name it
  (Ч even, Н odd, the automatic block's by their numbers), any where they
  do not tell.
- **How many it has:** its trains on the track by their ids; one put
  elsewhere, lifted and put again, put back by a placement in the
  server's next run, or taken into another train by its cars' lasting
  numbers and files (half of them or more); the numbers the points know
  are given to no new car. A train that has
  arrived counts until the host removes it: the server removes none.
- **Limits:** all the points' trains together (10), at most one train a
  step; none while the game is paused or the server is late (five late
  steps in a minute). The train is made up on a thread of its own, its
  car files read one a step. Where nothing suits, the journal says why
  once and the point looks again in 10 minutes, at once when it is
  changed or asked.
- **Whose:** the server's host's, in the window and at its console. A
  dispatcher's console may list the points (`spawn`), not change them.
- **Not yet:** the server does not drive these trains. TRAFFIC goes the
  way the junctions lie and `lay_free_route_to` holds one way whole to its
  end, without reversing: a train to a quarry would hold the line for
  tens of kilometres. It needs routes in pieces from station to station,
  meetings on a single track, the choice of a track to arrive on,
  reversing and the uncoupling of cars by where they go.
- **Empty or loaded** the cars come as their consist has them: the
  installation's consists name no loads, but the loaded cars' files carry
  one of their own (`cargo.md`, "The loaded file's own cargo", 2026-12-27):
  such a consist goes to be unloaded, one of empty cars to be loaded.

## Points where trains leave (2026-12-31)

At an exit a train that goes off the map is taken off the track: the other
end of the points where trains appear. There are none until the host puts
one or the route's author marks one.

- **An exit:** a place of the track and the way out along it, a name, on or
  off. Put on the window's map ("Точка выхода поездов") or by `despawn
  add`; its way out is towards the nearer end of the track, "Развернуть"
  turns it. Those of one name (both tracks of a double line) are one
  destination of the cars.
- **By the route's author:** a siding label «%E Новороссийск» (the letter
  Latin or Cyrillic) is an exit of that name at the label's end nearer the
  track's end. The host can switch it off or turn it, not rename or remove
  it: a label changed on the map changes the exit.
- **Who leaves** (`GameServer::trains_at_exits`): a TRAFFIC train the
  server drives, on its way out, when its leading end comes to the exit;
  the whole train goes at once. A player's train, a standing one and one
  that comes in over the exit are never taken. A freight train with a
  destination there leaves so: a TRAFFIC driver is put on it and told to
  go. Put the exit a train's length past the last switch or platform where
  the train should not vanish in sight.
- **The driving:** with an exit on its way a TRAFFIC train does not brake
  for the end of the track, nor for the signals, the route's end and the
  trains past the exit. It keeps to the signals before it.
- **The journal** says which train left, where, how many cars; the tab and
  `despawn` count the trains and cars gone since the server started and
  the cars sent there.
- **The cars' destinations:** `cargo.md`, "Off the map". «Случайные
  назначения вагонов» (the tab, `destination random on|off`) can be
  switched at any time and acts from the next car worked.
- **Kept** in `<data>/server/<route>/exits.json5`, as the points where
  trains appear; a file that does not read is put aside as `.broken`.
- **Whose:** the server's host's. A dispatcher's console may list the exits
  (`despawn`), not change them; a car's destination there it may order, as
  any other.
- **Not in single player.**

## Industry statistics (2026-12-09)

For an event that works the industry, the server counts what each player
did with the cargo (`include/openrts/server/industry_stats.hpp`):

- **Loaded and unloaded** (tonnes and cars, by cargo): from the cars' loads
  a player's openRTS sends as it works a pickup (`0x461C`, openRTS's body,
  `cargo.md`). What grew on a car he loaded, what shrank he unloaded; an
  empty car he began to fill is a car loaded, one he emptied a car
  unloaded. The pickups have no stock (RTS's are endless), so "loaded" is
  what went into the cars. A loaded file's own cargo (`cargo.md`, "The
  loaded file's own cargo") counts so too, as "cargo not named" until it is
  named.
- **Moved:** the loaded cars a player's train ran 200 m or more, each
  loading once (a car loaded again counts again), and the loads'
  **tonne-kilometres** and the loaded cars' kilometres. The run is the
  train's speed as its openRTS last told it (stale after 3 s: none) over
  the server's time; it is the train's driver's: its owner whose openRTS
  runs it, for a train the server runs the helper at its controls (else
  its first owner). A shunter pushing loaded cars gets them too.
- A car is known by its id in the server's world (`car_registry.hpp`), so
  couplings and cuts do not lose it; a car put back loaded (a placement)
  is learnt from the loads the server keeps when it first runs.
- **Seen:** the window's tab "Индустрия" (each player, the total, by
  cargo; "Считать заново"), the console's `industry` (`industry reset`
  counts anew).
- **Kept:** `<data>/server/<route>/industry/statistics.json` (plain JSON:
  since when, each player's record) and `statistics.csv` (UTF-8 with its
  mark, `;` between the fields and decimal commas, as a Russian Excel or
  Google Sheets takes it: a row a player, the total, then a row a cargo),
  written every 30 s while they change and at the stop. A new start on the
  route goes on from the JSON; counting anew keeps the old pair as
  `statistics-<YYYY-MM-DD_HH-MM-SS>`.
- Only openRTS's players count (RTS's own `0x461C` body says nothing the
  server reads). The players do not see it in the game yet.

## Open stores (2026-12-30)

The stores a route's author marked (`cargo.md`, "Open stores") have one stock
for everyone: the server moves it by the loads the players' openRTS sends as
they work a pickup, brings an idle one back to 70 %, and tells the players
once a second what changed.

- **Seen and set:** the window's tab "Индустрия", "Открытые склады": the
  cargo with the nearest place of work, how full (a slider), tonnes; the
  console's `stores`.
- **Kept:** `<data>/server/<route>/industry/stores.json`, those not at the
  usual share, written once a minute at most while they change and at the
  stop; a new start goes on from it.
- Players of the original RTS see the plain transfer; what they load does not
  move a stock.

## Works (2026-12-30)

The works (`cargo.md`, "Works") are the server's: it moves their stocks by what
the players load and unload at their pickups, runs the work, and tells the
players once a second what changed.

- **Seen and set:** the window's tab "Индустрия", "Переработка": each works
  with its recipes, whether it works or what it waits for, and its stock, typed
  anew where it should be another. "Изменить", "Удалить", "Добавить завод": the
  name, the places, the raw material and the products in tonnes, the minutes,
  what is there at first. The console's `works` shows them and sets a stock.
- **The host's own:** the first change copies the route's works into
  `<data>/server/<route>/industry/works.json5`; from then on that file is
  read in place of the route's. "Вернуть заводы карты" sets it aside as
  `works.old.json5`.
- **Stocks:** `works_stock.json` there, written once a minute at most while
  they change and at the stop; a new start goes on from it. A works changed
  keeps what it has, by its name and its cargoes.
- An openRTS from before 2026-12-30 does not say at which pickup it worked: the
  nearest works within 200 m that has the cargo is taken. Its pickups never run
  out for it and work any cargo. What players of the original RTS load is not counted.

## Voice records (2026-12-06)

With "Record the voice" in the start form (`--record-voice`; `record_voice` in
`server_window.ini`) the server keeps every talk it relays
(`include/openrts/server/voice_recorder.hpp`) in
`<the server's folder>/voice_records/<the start, YYYY-MM-DD_HH-MM-SS>/`,
the folder made at the first talk:

- each talk an Ogg Opus file, `<hh-mm-ss-mmm>_<nick>.opus` by this
  computer's clock at its start: the frames as they came, not encoded
  again (about 3 KB a second, some 11 MB an hour of talking); VLC, a
  browser, Audacity play it. Its tags: `ARTIST` the speaker, `DATE` its
  start, `OPENRTS_GAME_TIME` the game's time then, `OPENRTS_DISPATCHER`,
  `OPENRTS_ALOUD` (aloud, not on the radio), `OPENRTS_CHANNEL` (by radio:
  `train` or `station`, 2026-12-31).
  A frame lost on the way (UDP) and not brought back by the datagrams after
  it is written as a lost one, Opus conceals it on playing, so the talk
  keeps its length; one that comes late is dropped;
- `talks.csv` (UTF-8, `;` between the fields, as Excel takes it): a line
  for each talk ended: the date, its start and end to the millisecond, its
  length in seconds, the game's time at its start, the speaker, a
  dispatcher or not, how (by radio, by the station radio or aloud), the most who heard it at
  once, the frames lost, its file, the frames restored (brought back by the
  repeats, not among the lost; 2026-12-27, the last column, so the ones
  before it stand where they stood). A talk whose end frame was lost ends a
  second after its last one; one going from the radio to aloud, or to the
  other channel, is two.

The players are told: the server's hello says it
(`openrts_feature_voice_recorded`), and their chat window says "The server
records the voice."; each player and dispatcher coming gets the server's
line "This server records the voice of the game." in the chat. Without the
voice ("Voice between players and dispatchers" off) nothing is recorded.
The dispatchers' selector (the consoles' talks with each other in
openrts-arm) is carried by the same switch and is never recorded: the log
has a line "selector: <nick> talked N s, heard by M" for a talk.

## The packet dump (2026-12-12)

For taking a game apart afterwards (a coupling that went wrong, a player
thrown out): every package in and out, as it went, with its time and
connection (`include/openrts/server/packet_dump.hpp`). On from the start
with the start form's "Packet dump from the start" (remembered in
`server_window.ini`, `packet_dump`) or `--packet-dump [file]`; at any time with the window's "Packet dump"
(its size beside it while it writes) or the console's `packets on [<name>]`
/ `packets off` (`packets`: whether it writes, how much). A dump goes into
`<the server's folder>/packet_dumps/<YYYY-MM-DD_HH-MM-SS>.mpdump`, or
`<name>.mpdump` there (a name only: a dispatcher's console writes nowhere
else); a new one ends the one before.

The format is `tools/mp-capture`'s, and `tools/mp-capture/mp_dump.py`
reads it: `mp_dump.py <file>` (every frame), `--counts` (frames and bytes
per id and way), `--ids 4603,45EE --hex` (those, with their bodies),
`--conn 3` (one connection), `--from 120 --to 180` (seconds from the
start), `--nested`. `"MPDUMP1\0"`, then per frame f64 seconds since the
dump began, u8 kind (0 a client to the server, TCP or UDP; 1 the server to
a client by TCP; 4 by UDP; 6 a note), u32 connection, u32 n, n bytes
(u16 id, u32 length counting its 6 bytes, the body). What goes out several
packages at once is a frame each; the RTS login reply (no length field) as
it went. Notes (id 0, the text UTF-8): the dump's start with the version,
each connection opened (its address) and closed (why), the stop.

Not kept, their id and length alone (the length field says how long the
body was): the logins coming in (a dispatcher's password), the voice and
the chat (openRTS's chat, RTS's messages `0x4611`: the journal keeps no
chat text either). The rest stays: nicks, addresses, trains, their names
and notes. It is for the server's owner and those he hands it to, not to
be published. It grows with the players and their trains (each driving
train's positions 10 times a second, to every player near). At 4 GiB it
goes on in a new file (2026-12-20): `<name>_2.mpdump`, `_3` and so on, each
beginning with "continued from …" and the one before ending with
"continued in …"; the oldest files of that dump past the last 4
(`--packet-dump-keep`) are deleted, and the journal says where it goes on
and which file went. Other dumps in the folder are never touched. With
`--packet-dump-keep 0` it stops at 4 GiB as before.

**The network's journal lines** (2026-12-20, net.md "Keep-alive and
drops"): one line each, however many packages followed: a player let go
for silence ("nothing heard for 45 s"), for TCP stuck while his UDP came
("TCP stuck for 15 s while UDP comes: … his openRTS logs in again"), for
flooding; one line in 10 minutes for https on the port ("looks like https,
not openRTS", how many). A player let go has nothing more sent to him but
his goodbye; if his link takes not even that in 2 s, his socket is shut.

## The consoles' line (2026-12-18)

With `--signalling-line <file>` the server keeps a line of the native
interlocking for the АРМ (`openrts-arm`, native-signalling-implementation.md,
"A server's line"): several people sit at its consoles, one ДСП a station
and one ДНЦ a dispatch section, and work together as in the АРМ's own
simulator. It is a **trainer's line**: its stations come from the file and
its trains are the trainer's, the players' trains of the route do not run
on it (the route's own stations wait for the next stages of the native
signalling).

- **The consoles log in as dispatchers**: from the server's own computer
  without a password, from another with `--dispatcher-password` (and the
  name in the dispatchers' list, when one is given). In the АРМ: «Файл» ›
  «Подключиться к серверу…».
- **The time** stands while no console is on the line and runs once the
  first has come. By default every console may pause it, run it faster,
  switch faults on and add trains (a trainer shared by the group); the
  journal names who did what. `--signalling-no-trainer` leaves all that to
  the server.
- **The console**: `signalling` shows who sits where, the line's time and
  the traffic; `signalling pause`, `go`, `speed <1..10>`, `restart` (the
  scenario anew, everybody stays at his seat).
- **The journal** has «пульты: …» lines: a console came, took a seat, was
  refused (and why), left; a trainer's action and its author.
- **Traffic**: about 0.4 kB/s to a ДСП's console on the four-station
  trainer line.
- **The flow's limit**: the server takes about 20 messages a second from
  one console, 40 at once. A command over the limit is refused with its
  reason and the console stays connected; the journal gets one line when
  it starts («пульты: … шлёт быстрее предела…») and one a few seconds
  later with the count of what was left, not a line a command.
- **The game as a console**: a game logged in as a dispatcher has the
  button «АРМ ДСП / ДНЦ: открыть окно»; its АРМ sits on the same line as
  the `openrts-arm` programs.

`server/src/signalling_host.cpp` (the host), `signalling/sim/room.hpp` (the
line with several people), `net/v2/signalling.hpp` (protocol v2's messages
48–79).

## The interlocking on the route (2026-12-18, experimental)

With `--signalling-route` the server keeps the native interlocking on the
route itself (native-signalling-implementation.md, stage 1): the route's
stations with their switches, signals and route tables, over the game's
own trains. It is **off by default**, and without the option nothing of
the server changes. It cannot be given together with `--signalling-line`
(one line a server).

- **At the start** the line is built from the route's track and route
  database (Kuban: 14 stations, 2 437 routes, under a second); a route
  that gives none leaves a line in the journal and the server runs
  without it.
- **Occupancy** comes from where the trains stand on the server's track,
  every step. A player's train that went silent on the move is «not known
  where»: its sections show as unknown.
- **Switches**: a route's switches are thrown on the server's track and
  locked there until the route lets them go, so nobody throws them from
  the game. A free switch a player throws in the game is taken as a throw
  asked of the interlocking; one it holds is put back, with the reason in
  the journal. A run-through raises the alarm.
- **The server's own routes are the interlocking's** (one route system):
  `route <train> <signal…>`, `route from` (no train), the map's «Задать
  маршрут», a train's hand route, the `.rtsdb` segments (`segment`) and
  the mods' routes are ways on the track, and the interlocking is asked
  for each: the routes of its table along the way, from every station's
  signal the way passes, and by themselves the switches no route covers.
  The answer names them («маршрут поезда 1 (№6002): 3107 м;
  централизация: Ч → IIП») or says why not in the interlocking's words:
  no route of the table from a signal along this way, a hostile route, a
  switch locked. What can pass (an occupied section, the stretch's
  direction, which the server asks to turn) waits in the interlocking's
  queue. Only the
  server's own routes wait there: a route a dispatcher asks from his
  АРМ is refused with its reason when it cannot be locked at once
  (rules 11). The consoles' queue names who put each waiting route
  («Поставил»): «сервер: поезд № 2001», «игрок … с карты (поезд №
  2001)», «карта сервера», «консоль сервера», «мод …»; the station's
  ДСП (or the ДНЦ who controls it) may take it out of the queue. A cancel
  is the interlocking's, with its 3 min (1 min a shunting route) when a
  train is on the approach (`--no-release-delay`: 4 s). A train that has
  run its way or left it by another one, or given a new one, leaves
  nothing locked: the routes it has not come to are cancelled, unless
  another train's way shares one. A train that rolls back from where its
  way was laid keeps it (testers, 2026-12-26: such routes stood locked,
  nobody's, till a dispatcher cancelled each at the station). `junction <node> <branch>` asks
  the interlocking for its switch and is refused with the reason where a
  route holds it. A reception by the invitation signal is given at a
  dispatcher's console, not by these commands. The server still keeps
  the way itself (the distance left for the players, the current by the
  route, the segments' queue), and track outside the interlocking's
  graph is held and opened as before.
- **Signals**: a station's signal opened by a route is opened the RTS way
  (its unit `open`, its own scripts light it), the shunting white and the
  invitation as the console's routes do; closed, the unit is manual
  again. Only manual units are driven: the automatic block and the units
  the route database leaves automatic stay as they are.
- **The time** is the server's game time (its speed, its pause).
- **The console**: `signalling` (the state, the step's time), `signalling
  stations`, `trains`, `routes <station> [<signal>]`, `route <station>
  <signal> <end> [shunt] [В1 …]` (the variant buttons, for another way than
  the main one), `cancel <station> <signal>`, `switch <station>
  <number> plus|minus`, `seats`, `free <name>`, `auto <station>|all
  on|off`, `far <station>|all on|off`, `snapshot` (into
  `<data>/signalling/`), `history [check]`, `case <station> <signal> [words]`,
  `cases` ("A wrong signal reported"), `compare [on|off|report]` (below). A station by its name, its beginning or its
  number in `signalling stations`. `far` lets a route be set at the
  station past its first train signal to a far one at once, from a
  dispatcher's console or by `signalling route` (off by default and after
  a restart; native-signalling-implementation.md, "Compound routes").
- **The journal** has «централизация: …» lines: every route, switch,
  signal and alarm of the interlocking.
- **The dispatchers' consoles** (`openrts-arm --connect`, or the game
  logged in as a dispatcher) sit on this line as on a trainer's: they log
  in as dispatchers (from another computer with `--dispatcher-password`),
  get the stations' diagrams and the route tables from the server and
  take a seat, one ДСП a station, one ДНЦ a section. What differs from a
  trainer's line:
  - **the trains are the game's**: the players' and the server's own, with
    the numbers the game gives them; the window «Линия» stands where
    «Тренажёр» was: the server's time (a console does not run it), the
    trains with who drives each and where it is, the seats. Faults are
    only what happens in the game; nothing is switched on from a console;
    the windows of a train's card show its cars one by one, by
    destination and by cargo, and what its locomotives have run in the
    session, and a dispatcher writes there what the game does not know
    (native-signalling-implementation.md, «The cars' windows»);
  - **a station nobody holds keeps what was set**: its routes stay, no
    automation sets new ones (`signalling auto <station>|all on` turns
    the through routes' automation on for the stations nobody holds; it
    receives a train coming by the wrong track of a stretch at the entry
    signal from the wrong track as soon as the train is on that track or
    sent onto it, so the cab signal shows it a proceed over the free
    stretch: rules 13; it asks for a stretch's direction only for a
    train of its own waiting to depart, and leaves a direction a player's
    way or a console changed for 5 minutes or until a train has gone
    over the track: rules 14, native-signalling-implementation.md). A
    ДСП asks for the station («Запросить управление»), the ДНЦ — or the
    server where there is none — gives it, he takes it;
  - **a seat waits 60 s** for a console that lost its link: the station
    stays its ДСП's, and he comes back to it. `signalling seats` shows
    who sits where, `signalling free <name>` frees a seat at once;
  - **the diagrams** are built from the route, with their own spacing for
    a console; a station larger than the window scrolls and opens at its
    main tracks;
  - **a move out beyond the station's border** (shunting past an entry
    signal onto the stretch) follows the stretch: by the right track of a
    double-track stretch on the ДСП's word, by a single track or the
    wrong track with a two-way block with the stretch's key-staff taken
    out on the console; in every case with the consent of the
    neighbouring station's ДСП and of the ДНЦ (a seat nobody sits at:
    the server consents, and the journal says so);
  - **consoles of an older build** are told so and refused: the line of a
    real route needs this build's АРМ.
- **The map console** (the server's window): a right click on a station's
  signal or switch has the lines «Централизация: …» — a route from the
  signal to one of its ends, its cancelling, a switch's throw; what the
  interlocking refuses comes back with its reason.
- **The train graph (ГИД)** of the consoles writes itself on a real line
  too: the threads of the players' and the server's trains (arrival,
  departure, passing, found from the track sections each train
  occupies), the dispatchers' own marks («Правка мышью» in the graph's
  tools), the mark of a train held before a closed entry signal, the
  ДНЦ's possessions («окна») and speed restriction warnings, and a
  train's arrival, departure or passing put by hand where the automatic
  mark did not come (possessions and warnings: the ДНЦ of that section
  only; a mark by hand: the station's ДСП or the ДНЦ; native-signalling-
  implementation.md). They close no track and change nothing in the
  interlocking; a console of v0.78.0 or older does not get them. The
  server keeps the events and the marks while it runs and gives them to
  a console that takes its seat later; a restart begins the graph anew.
  A running time over its norm is marked where the line's file gives the
  stretch's `running` times: a trainer's line (`--signalling-line`) may,
  a real route's line has none yet.
- **Not yet**: its state in the server's saves, the ДНЦ's view of a
  branching line (it draws the stations in one row). On Kuban 31 of the
  1 656 ways of the route database's station routes pass a signal no
  route of the table leaves along them (Краснодар-1 «ЧМII», Тимашевский
  обход «Н» and «Нд»): such a segment waits with that reason.

`server/src/signalling_route_host.cpp` (the host),
`signalling/src/occupancy.cpp` (the occupancy), `signalling/route/` (the
line from the route and its files for the consoles).

### The two signallings compared (2026-12-28)

With the interlocking on the route two programs work out what every
signal shows: the route's scripts light the game's masts, the
interlocking's rules (РУ-56-2018) the dispatchers' consoles. In most
places they agree; `--signalling-compare` (the checkbox in the server's
start form, `signalling compare on` at the console) writes down where they
do not. **It only looks.** Nothing of the game or of the interlocking is
changed by it, neither side counts as the right one, and nothing is put
right by itself.

- **What is compared**: every mast by the lamps it lights, with the
  lamps of all its heads together; a border without lamps (АЛСО) by the
  cab signal's code. Left out, and counted: borders the line made where
  the route has no mast, masts where no block ends. A pair of pictures
  counts once it has stood 2 s of game time: the one follows the other
  with a delay.
- **How far apart**, the worst first: one is open, the other closed;
  another speed past the signal; another word of the next signal; other
  lamps, the same meaning.
- **The cause**, as far as what each of them saw tells it: the signal held
  by hand; a block signal openRTS has on no stretch; the stretch running
  the other way (the route's signals have no direction, the
  interlocking's go dark); a station signal the route leaves automatic;
  the game's signal not following; the switches leading elsewhere for the
  game; one sees a train and the other does not; the mast without such
  lamps; a lamp openRTS does not know of; no next signal known to openRTS;
  different next signals; the difference coming from the next signal;
  else the same seen and another picture shown.
- **The journal**, `<data>/signalling/compare-<date>-<time>.jsonl`: a line
  of JSON a case, one from its beginning to its end, not one a step:
  - `case`, `group`, `time`, `tick`, `station`, `signal`, `key`, `kind`,
    `lenses` (as openRTS has them), `mast` (the most the mast lights),
    `difference`, `cause`;
  - `game`: the lamps, each unit's mode and aspect, its next signal, each
    head's type, state, draw state and the one before it, and what its
    script reads (`enabled`, `features`, `route_set`, `block_state`);
  - `native`: the aspect, the lamps, `rule` (the name of the aspect table's
    rule that gave it: `entry.diverging.next_closed`; since 2026-12-31),
    `mast_rule` (the replacement by the mast's lenses, where there was one),
    the next signal;
  - `route` (name, phase, its switches: wanted, where they lie, locked),
    `sections` ahead (free or occupied, locked, by what train),
    `direction` of the stretch;
  - `{"end": <case>, "seconds": …, "how": …}` when it is over: `same`,
    `changed` (to another pair, a new case) or `stopped`.

  Of one signal in one group three cases are written in full, the rest
  counted; of a group that says something else to a driver one snapshot of
  the interlocking is kept (24 a session). At 32 MB the journal stops
  growing. No player's name is in it. Lines are written by a thread of
  their own.
- **Read afterwards**: `openrts-signalling --journal compare-….jsonl` lists
  the groups, the most frequent first; `--case 12,40` shows cases as cards,
  both sides' lamps and what each saw; with `--root <game> --route <name>`
  the group's snapshot is restored too and the signal's aspect in it told
  beside the journal's. A snapshot of the server's is not one of the
  trainer's: the АРМ does not open it.
- **At the console**: `signalling compare` (how many compared, how many
  agreed, the time and the memory it takes), `signalling compare report`
  (the groups), `signalling compare on|off`. At the end the same goes into
  `compare-<…>-summary.txt`.
- **What it takes**: a look twice a second of game time, on the installed
  routes 0.03 ms (Kuban, 865 signals) to 0.11 ms (Kievskij hod, 2 420).
- **The exercise**: `openrts_signalling_compare_test <game> <route>
  <minutes> [<seed> [<trains> [off]]]` runs freight trains, dispatchers'
  train and shunting routes, cancels and stretches turned by a seed, far
  faster than the clock, and leaves the journal. The test
  `openrts.content.signalling_compare` runs one on Kuban with the
  comparison and without it: every head and the interlocking's whole
  state are the same all the way.

Code: `server/src/signalling_compare.cpp`.

### Why a signal shows that

- **On the server's map**: a right click on a signal → «Почему так?». With the
  interlocking on the route: its conditions one by one, `+` met, `−` not met, `?`
  what is not known, the rule its lights were chosen by, and the conclusion
  first. With it and without it: what the route's own script went by, as far as
  it is known (which lights a script chooses, and why, is its own).
- **At the console**: `signalling why <station> <signal>` (a block signal of a
  stretch by the station at its end: all of that name there); without the
  interlocking `signal <item|name> why`.
- **In the АРМ** it is in the signal's card, for the ДНЦ in the card of a
  stretch's track, and in the review of a case. The console works it out itself:
  nothing new is sent, a server or a console of v0.81.0 works as it did.

The checks and how it is made: native-signalling-implementation.md, "Why a
signal shows what it shows".

Code: `signalling/src/explain.cpp`, `signalling/src/conditions.hpp`,
`dispatch/src/why_block.cpp`, `server/src/signalling_masts.cpp`
(`script_why`).

### Zones lit by openRTS (2026-12-31)

A map's `signalling.json5`, the map's own or a mod's, may name zones,
stations and tracks of stretches, where the signals are lit by the
interlocking and not by the map's scripts (signalling-file.md: the file, the
borders, what the masts cannot show). Without the file nothing changes.
Players and consoles need nothing for it: they get the lights as before.

Who lights them is chosen in the start form («Огни в зонах карты»), by
`--signalling-lights openrts|map`, or while the server runs by `signalling
lights map|openrts [<zone>]`: only with the zone's tracks free and no route
set there, else the answer says what is in the way.

Code: `server/src/signalling_lights.cpp`.

### A wrong signal reported

A signal shows not what it should: the dispatcher presses «Сообщить об
ошибке СЦБ…» on its card, the driver «Ошибка СЦБ…» on the F4 card (the
signal ahead; another by the list, or by a click on the map). One line of
words and, if known, what it should show. The server writes a case into
`<data>/signalling/cases`: that signal both ways and the last five minutes
of the line (`signalling-recordings.md`, "The case's file"). It works with
the interlocking on the route, without the comparison too.

- **It has nobody's name**, no address, no chat, no voice. The journal of
  the server's own says which signal, not who.
- **Not too often**: once in 15 s and 30 times an hour from one person. The
  folder holds 256 MB at most: once it is full the server takes no more and
  says so; it deletes no case by itself.
- **Looked at in the АРМ**: «Файл» → «Ошибки СЦБ: случаи…» lists the server's
  cases, fetches one and opens it; «Последние пять минут участка» fetches the
  history as it is now, without a case (once in 3 s at most).
- **At the console**: `signalling case <station> <signal> [words]`,
  `signalling cases`, `signalling history` (how much is kept and what it
  takes), `signalling history check` (played again beside the server, the
  states compared).
- **Where**: files are written, read and played on a thread of their own.
- **Older programs**: a console below level 11 and a game below revision 8
  are told nothing of it and work as they did.

Nothing here changes a signal, and no difference is put right by itself.

Code: `server/src/signalling_cases.cpp`, `dispatch/src/case_desk.cpp`,
`dispatch/src/case_review.cpp`, `viewer/src/signal_report.cpp`.

## Helpers

- **openRTS players** say `0x45F4` after their login; the server answers.
  Such a player may get the world without a train (an `rts1.exe` without one
  still waits in the menu, `0x4703`): only when he asks (the menu's "Войти
  без поезда", `--mp-no-train`); otherwise he waits for the dispatcher's
  train as in RTS (since 2026-11-21).
- **Asking** (`0x45F5`): a player asks to help on a train. The server asks
  its owner (an openRTS player in play) and tells the helper "waiting"; the
  owner takes him or refuses. Not possible: no such train, nobody drives
  it, he drives it himself, or one side is not openRTS.
- **The dispatcher** makes a player a helper with `helper <nick> <train>`,
  as RTS's dispatcher assigns helpers, without asking; `helper <nick> off`
  ends it. `users` shows who helps where, and who is an openRTS player.
- **The streams:** the owner's `0x45F6` (his cab) goes to his helpers on
  that train, a helper's `0x45F7` (his hand) to the train's owner. Nothing
  else takes them.
- **It ends** when the helper or the engineer leaves, the train is given to
  another, taken back or removed, or either side says so; both are told.
- **Owners** (2026-11-30, `docs/train-owners.md`): a newer openRTS is a
  train's owner, not a helper: `owner <train> <nick> [off]`; the
  dispatcher's console: "Сделать совладельцем" by the player chosen,
  Track control's train menu "Добавить совладельца (игрока)"
  (2026-12-12: "Отдать игроку" took the train from the one driving it).
- `docs/net.md`, "Players and helpers", has the client's side.

## The code

| | |
|---|---|
| `server/src/server_route.cpp` | the route: network, signals with their scripts and world placements, paths, consists made into cars and records, the counts |
| `server/src/game_server.cpp` | users, login, snapshot, the relays, junctions, signals, trains, couplings, the dispatcher's actions; no sockets |
| `server/src/tcp_server.cpp` | TCP: an accepting thread, a reader and a sender per connection; RTS's limits (a login of 64 bytes, packages of `0x3C00`) |
| `server/src/console.cpp` | the commands |
| `server/src/industry_stats.cpp` | the industry's statistics: loading, unloading, the loaded cars' runs; JSON and CSV |
| `server/src/freight_maker.cpp` | a freight train made of what is installed for a place of the route: the cars by its industries, the engine by the line and the load |
| `server/src/exit_points.cpp` | the points where trains leave: their file, the route's own labels, the trains taken off, the `despawn` command |
| `server/src/spawn_points.cpp` | the points where trains appear: their file, their trains counted, the trains put, the `spawn` command |
| `server/src/session.cpp` | a running server: the route loaded, the port open, the game, console lines; the program and the window run one |
| `server/src/server_window.cpp` | the window: the start form and the console on the map (built when ImGui, GLFW and WebGPU are; `wgpu_native.dll` is loaded only when the window opens) |
| `trackmap/src/track_map.cpp` | the route's map, shared with the viewer's Track control: track, junctions, signals, places, stations, trains, lines and marks of its owner, picking, tooltips |
| `ui/src/text.cpp`, `ui/src/fonts.cpp` | the Russian texts (`tr`) and the fonts, shared with the viewer |
| `server/src/main.cpp` | `openrts-server` |

## Checked

- `tests/industry_stats_test.cpp`: loading in steps, a moved car at 200 m
  once a loading, tonne-km, an empty car and a driverless run counted for
  no one, a car first seen loaded, JSON back and forth, the CSV; and in
  `tests/server_test.cpp` through the server: Alice's `0x461C` loads 60 t,
  Bob's positions at 10 m/s for 30 s make 300 m and 18 tonne-km, a
  standing train none, Bob's unloading, the `industry` command.
- `tests/spawn_points_test.cpp`: on a made-up station and stock the
  engine by the line (no wire, one current, sections, two currents on the
  way, a gap, a section switched off), only the cars that suit with their
  destinations, the host's choice of consists and place, the room and the
  load; a train on its free track with its number and destinations in one
  step, one kept and no more, the track taken, a train put again counted
  by its cars, the server's next run not taking other cars for them, the limit, the pause, a late server, "nothing suits" told
  once; `check_place` by junctions, standing and running trains and
  routes; the file back and forth, broken, newer, with values out of
  bounds; the `spawn` command. With an installation
  (`openrts.content.spawn_points`): Kuban, electrified, and Uspensk,
  without a wire: trains for a fifth of the long tracks, every engine
  by the line, every car with a way to its place.
- `tests/server_test.cpp` `traffic()`: a TRAFFIC train stands till RTS's
  `0x4505`, sends its place every 0.5 s and its motion while it moves,
  stops 10 m short of the track's end over the junction as it lies,
  turned goes back to the other end, takes `0x4508` (no faster, the
  players told), stops 10 m short of a standing train, couples to it
  with `0x4509`, stops when told on the move, is not driven once STATIC.
- `tests/server_test.cpp`:
  - on a synthetic track: the refusals, the reply, the snapshot, the
    relays, junctions and locks, a coupling and a cut with the live
    capture's order of packages, pause and time, a reconnect, a takeover,
    flooding;
  - the chat and the voice: lines to everyone, to one player, the history
    once, the flood limit; the voice by distance, none beyond 10 km, the
    dispatcher at 70 %, within his radio zone alone when he has one (the
    consoles told every dispatcher's; a rectangle too, 2026-12-21, and an
    older console's circles alone taken as before; none again:
    everywhere), five talks a
    listener, the voice off; within 15 m
    heard directly with the speaker's place, aloud within 50 m alone and
    not by the dispatcher, a dispatcher's "aloud" by radio; the voice
    recorded: the players told, the Ogg Opus pages and their CRCs, a lost
    frame kept as lost, talks.csv;
  - the radio call (protocol 2, `radio_call()`): filled in by the server,
    to those who would hear the caller's voice by radio with how they hear
    it, back to him with how many heard it, one in 4 s, the dispatcher's
    radio zone, to one nick alone, another channel dropped;
  - over TCP: openRTS's own client (`net::RtsConnection`) logs in, gets
    the train the dispatcher gives it, and the world;
  - the network's steadiness (`network_steadiness()`,
    `transport_steadiness()`, 2026-12-20): the silence limit, flood by rate
    not by a burst, TCP stuck while UDP comes, a train's sound one message
    or packages by the player's revision, the same nick back with his
    train, a stalled client's queue one value a key, a dropped connection
    freed at once, TLS on the port told once; the packet dump going on in
    a new file at its limit, the oldest of its files deleted, another dump
    untouched;
  - with an installation (`openrts.content.server_kuban`): on the 2025
    build's Kuban (TDB 1653 nodes) its counts 1653 / 4074 / 3 / 3 and
    1951 heads as the live server's; on another (the 2026-11 build redrew
    its track: 1647 / 4241 / 3 / 3, 1953 heads) the counts as its TDB writes
    them and a snapshot with every junction and head; an ED9M at a
    path's start, a signal held at stop and a junction thrown from the
    console reaching the player; a route from the ED9M to the signal "1"
    (4 472 m, 11 junctions held) whose junction a player cannot throw;
    the signal units (2026-11 build: 1 405, 503 automatic block, 902
    manual, as its route database), the route opening its 5 manual
    signals facing the train (APPROACH_2, CLEAR_2, APPROACH_1 and two
    shunting ones at STOP_AND_PROCEED; `0x460C` with mode 1) and closing
    them when cancelled, a block signal held at STOP (`0x460C` mode 0),
    open / automatic block / close / defaults on a manual signal, a whole
    type under automatic block and every signal back to its defaults;
    a console getting every unit's `0x4618` after its world and its own
    `0x4618` holding a unit at STOP (sent back) and putting it under
    automatic block; a type shown as normal, "set as defaults", the save
    into a temporary data folder and the route loaded again from it (the
    same modes, the type, 896 of 901 names).
  - `tests/server_test.cpp` (`route_database`): a route database read,
    written with other units and types and read back, the rest of the
    file as it was.
  - Kuban's station routes (182 points, 828 routes and paths laid both
    ways), a segment from the ED9M's track set (552 "НМ4БП => Н1": 10 of 10
    junctions at their branches, the train's route holding them, its
    signals open, the console's `0x450B` and `0x450E`), the next one from
    its end queued, one elsewhere refused ("no way"), a console's `0x450B`
    answered and one of another database refused, the cancels (the train's
    route and signals gone).
  - At the load no head dark and most of Kuban's manual `-also` heads at
    STOP_AND_PROCEED (red); the console's `heads` against
    `openrts-net-dump --heads` of the live capture's first snapshot: all
    1951 heads the same in aspect, draw state and mode on the 2025 build's
    Kuban after 40 s; every SignalUnit of both builds on its unit, the
    modes as the files give them.
  - Kuban's "Собрать маршрут": from the ED9M's head the three routes from
    its track 4БП (552, 555, 558) past half a track nothing starts from,
    then on from the end of a route onto the stretch, station after
    station (Краснодар-2, Витаминкомбинат, Титаровка); `next` at the
    console from the train and from its segment's end.
  - `tests/server_test.cpp` (`station_segments`): on the switch track a
    station route through the junction set (thrown, held), the train on it
    (3) and past it (4, then gone), the console told each; an unknown route
    or train refused. (`route_database`: route points, routes and paths read
    and kept by the save.)
  - `tests/server_test.cpp` (`session`, with an installation): a session
    refusing a route that is not there; Kuban's started on a free port,
    a console line placing the ED9M, its cars on the map, segment 552's
    route leg for the map, no route to the place its head stands on,
    `quit`.
  - The window by hand and by its picture (`--capture`): the start form
    (filled in from the arguments, as last started without them), Kuban's
    console with the ED9M placed and its segment set.
  - `tests/signal_test.cpp` (`test_dispatched`): units on a synthetic
    track, `enabled` = the mode, automatic block reading the unit ahead,
    an aspect the type lacks, a train closing the open signal it reaches;
    (`test_manual_repeater`) a manual repeater following the signal
    ahead, closed by a train's head too, a manual train signal and a
    held aspect not.
- By hand, 2026-11-09: two openRTS clients on `openrts-server` with Kuban.
  Each got an ED9M at a path's start, the world (555 junctions, 1951 heads), the
  other's train in its place, its lights, sounds and look.
- Not yet checked: `rts1.exe` on it. The login, the counts, the `0x4601`
  layout (13 bytes, in the menu too) and the snapshot follow the live
  capture byte for byte.
