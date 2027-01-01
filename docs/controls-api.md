# The cab for your own programs

A program on the same computer can read the cab (controls, gauges, lamps)
and work it: real needles, a panel of lamps, a board that is no joystick. A
joystick or a board Windows sees as one needs no program:
[Control desks and joysticks](control-desk.md).

Off by default. Switched on in Esc → "Controls" → "Desks and joysticks":
"Other programs on this computer may read and work the cab". Built
2026-12-25, protocol 1.

## Connection

TCP, `127.0.0.1`, port 47616. One JSON object a line, UTF-8, `\n` at the end.
The program speaks first:

```json
{"type":"hello"}
```

Why lines over TCP and not WebSocket: Python, C# or a small bridge to an
Arduino speak it with a socket and a JSON parser, no library needed. It also
shuts the door to browsers: any page the player opens may send requests to
`127.0.0.1`, and a WebSocket server has to check whose page it is. Here
whatever does not begin with `{` (every HTTP request and WebSocket handshake
begins with its method) is answered 403 and closed, whatever its `Origin`.

Up to eight programs at once. A line is 16 KB at most.

## What the game says

`hello`, once:

```json
{"type":"hello","api":1,"game":"openRTS 0.78.0"}
```

`cab`: the cab the player works, at the start and each time it changes;
`"locomotive":null` when there is none (another player's train, on foot
outside the driven train).

```json
{"type":"cab","locomotive":"ЧС7-187",
 "controls":[
  {"name":"C_395","label":"Тормоз поезда","role":"train_brake",
   "positions":[{"position":"I","label":"I зарядка"},{"position":"II","label":"II поездное"}]},
  {"name":"C_254","label":"Тормоз локомотива","role":"independent_brake","smooth":true,"positions":[]},
  {"name":"C_TIF","label":"Тифон","role":"horn","button":true,"positions":[]}],
 "gauges":[{"name":"ST_GM","label":"ТМ","low":0,"high":10}],
 "lamps":[{"name":"L_T","label":"Тормоз"}]}
```

`state`: first everything, then only what changed.

```json
{"type":"state",
 "controls":{"C_395":{"position":"II","at":1}},
 "gauges":{"ST_GM":5.203},
 "lamps":{"L_T":false},
 "train":{"speed":41.27,"brake_pipe":5.2,"equalising_reservoir":5.21,"main_reservoir":8.4,
          "brake_cylinder":0,"line_voltage":3120,"line_current":412.5,"signal":"green"}}
```

- `controls`: the position a control is in or on its way to; `at`: where the
  handle is now, in positions from 0, between two while it moves. `"off":true`:
  the cab has it switched off.
- `gauges`: the cab's needles by their names in its file, in the units of
  their scales (`low` .. `high`; a speedometer's may be m/s: the ЧС7's is
  0 .. 62.5).
- `lamps`: lit or not.
- `train`: the same in every locomotive. Speed, km/h; pressures, kgf/cm² as
  the cabs' gauges; the line's voltage, V, and current, A; the locomotive
  signal: `green`, `yellow`, `red_yellow`, `red`, `white`, `out`. `null`: not
  known here.

Pressures come to 0.001 kgf/cm², finer than a needle shows, and are the
values the needle goes to, without its swing. The trains are computed 20
times a second, and a pressure that moves is told each time; more often there
is nothing new. Messages come up to 25 a second, or as many as asked for
(`rate`), never more than the game draws frames.

## What a program may ask

Any of them with an `id` (a number or a string): the answer has the same.

| Message | What it does |
|---|---|
| `{"type":"set","control":"train_brake","position":"V","id":1}` | the control goes to a position, one after another |
| `{"type":"set","control":"independent_brake","at":2.35}` | the same by number; between two for a `smooth` one |
| `{"type":"press","control":"horn"}` | a button down, held till `release` or till the program goes |
| `{"type":"release","control":"horn"}` | let go |
| `{"type":"draw","control":"train_brake","at":2.4}` | the handle drawn there, between two positions too: the picture only |
| `{"type":"rate","hz":50}` | changes at most so often, 1 .. 100 |
| `{"type":"state"}` | everything once more |

`control`: a name from `cab`, or a role, the same in every locomotive:
`throttle`, `reverser`, `train_brake`, `independent_brake`, `vigilance`,
`horn`, `whistle`, `sander`, `epk`, `engine_release`. `position`: a name from
`cab`; the reverser's are `back`, `0`, `forward`; `"key out"` for a control
with `"key":true`.

The answers:

```json
{"type":"done","id":1}
{"type":"error","id":1,"error":"refused","text":"the controller is not at 0"}
```

`done` for `set` comes when the control is there. `text` is in the game's
language, `error` is one of:

| `error` | Why |
|---|---|
| `refused` | the cab does not let it (an interlock, the DLL) |
| `replaced` | another command came for the same control |
| `no_cab` | the player has no cab to work, or went to another |
| `no_control`, `no_position` | not in this cab |
| `a_button`, `not_a_button` | press it; or set it |
| `bad_message`, `unknown_type`, `too_many` | the message itself |

A command goes the same way as a click of the mouse: the same interlocks,
the same refusals, only the player's own cab. A server sees nothing new.
While the player holds the control with the mouse, a command waits. A control
put between two positions stays there while the program is connected. While
the game is paused, `set` waits for it to go on.

### The handle as it is drawn

`draw` says where the real handle stands, so that the one in the cab moves
together with it. `at`: its place in positions from 0, 2.4 for a little past
the third. The locomotive's DLL and the network get nothing of it: the
position is what `set` gives. A program with a real handle sends both:

```json
{"type":"set","control":"train_brake","position":"III"}
{"type":"draw","control":"train_brake","at":2.4}
```

- `draw` as often as the handle moves, `set` when it comes to another
  position, `set` first. The handle is drawn in the frame `draw` comes in,
  without smoothing. `draw` without an `id` is not answered; an error is.
- The handle is drawn at `at` while the control is where the program's last
  `set` sent it, or on its way there, and `at` is less than a position from
  that place. Without a `set` of the program's own (the control is worked by
  something else): while `at` is less than a position from where the control
  stands.
- Otherwise it is drawn where the cab has it: the cab refused, the player
  holds the control or has moved it, or it was sent and has not moved for
  half a second. A `set` the cab lets through brings the picture back.
- `"at":null`: drawn where the cab has it again. So it is when the program
  goes and when the player goes to another cab.
- Of two programs the last to speak of the handle draws it. An axis with
  "The handle in the cab is drawn by the axis" that works the control goes
  before both.

`state` tells where the control is in the cab, not where it is drawn. A game
older than `draw` answers `unknown_type`.

There is nothing else in it: no files, no chat, no server, no other trains.

## The example

`tools/cab-api/cab_client.py` (Python 3.8, nothing to install):

```
python cab_client.py list
python cab_client.py watch brake_pipe main_reservoir
python cab_client.py set train_brake V
python cab_client.py draw train_brake 5.3
```

It is also a module: `Cab().states()` gives the changes, `set`, `press` and
`release` wait for the answer, `draw` does not. The top of the file shows how
to pass a pressure on to a board over a serial port and how to follow a real
handle.

## Not there yet

- What the КЛУБ and other screens show as text: only the signal and speed
  are given, as values.
- Cars behind the locomotive.

## Code and tests

`viewer/src/cab_api` is the protocol (no sockets), `line_port` the port. No
thread of its own: the sockets are read once a frame, only while the switch
is on. The test is `openrts.cab_api`. `OPENRTS_TEST_CAB_API=<port>` switches
it on for one run.
