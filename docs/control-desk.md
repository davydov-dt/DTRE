# Control desks and joysticks

The player's own desk: a joystick, a wheel or a home-made board with
potentiometers, encoders and switches works the controls of the cab. Several
devices work at once. Built 2026-12-25; the
[gamepad](players/controls.md#gamepad) is apart from it and works as before.

A board Windows does not see as a joystick, real gauges and lamps go through
a program of your own: [The cab for your own programs](controls-api.md).

## Assigning

Esc → "Controls" → "Desks and joysticks", or the same window from the cab.
The controls of the cab the player sits in are on the left.

1. Choose a control and press "Assign".
2. Move the handle from stop to stop, or press the button.

That is all. What can be changed after:

- **An axis** is divided into the control's positions evenly. "The desk's
  handle is now in:" puts a position where the handle stands now; a border
  between two is moved with the mouse. "The positions on the handle": a
  position the real handle does not have is taken off. "The other way
  round" and "The travel again" speak for themselves.
- **A smooth control** (a precise one of the cab, the locomotive's brake
  valve) takes the axis's value between its positions; the division then
  says where on the axis each position is. "Smoothly, between the positions
  too" turns it into steps.
- **"The handle in the cab is drawn by the axis"**: the handle on the screen
  moves together with the real one, between the positions too:
  [The handle as it is drawn](#the-handle-as-it-is-drawn).
- **A button** puts the control in a position while it is down, is a switch
  (on while down), turns the control over, or moves it a position up or down
  (an encoder).
- **"A button for each position"** asks for the buttons one after another:
  for a handle that closes its own contact in every position. Between two
  positions no contact is closed; the control stays where it was.
- **"In this cab only"**: an assignment works in every cab that has the
  control, or in this one alone; there it goes before the general one.

## Which control is which

There are no lists of locomotives. A control is known by its role, and the
role by the keys the cab itself gives it (`AssignKey` in the cab's `.sd`):

| Role | Keys |
|---|---|
| controller | D / A |
| reverser | W / S |
| driver's brake valve | ' / ; |
| locomotive's brake valve | ] / [ |
| vigilance, horn, whistle, sand, EPK key, locomotive's release | Z, Space, B, X, N, / |

A survey of an installation of 273 cabs found these keys on the same
controls everywhere. The other controls are known by their name and caption,
so an assignment works in every locomotive of the family.

Positions are named, not numbered: the valve's from I to VI (from the
`BR_*` keywords or the captions), the reverser's back / 0 / forward, the
locomotive's valve from the release up, the others' by their captions. They
always go one way (more traction, forward, more braking) whatever the order
of the cab's `States`. A division made for one valve fits another whose
handle has more or fewer of the same positions.

If a cab model has two desks, the assignment works the one within reach.

## The cab repeats the desk

A control moves one position after another, by the same calls as a click of
the mouse; a smooth one by the same as a drag. So the DLL's interlocks, its
refusals and the network see nothing new. Without the mouse's right to a
control (another player's train) the desk has none either.

- **Standing** (up to 0.3 m/s): sitting down in a cab, changing it or
  plugging the desk in puts the controls where the real handles are.
- **On the move** a control whose real handle stands elsewhere waits, and
  the screen says where each is. It is taken over when the real handle
  passes the cab's position, when it is moved further the safe way (more
  braking, less traction), or when the train stops. A desk plugged in with
  its valve in VI does not stop the train.
- **Unplugged**: the controls stay as they are, held buttons are let go. The
  assignments stay and work when the desk comes back.
- **The cab does not let it** (the reverser with the controller off 0, an
  interlock): the window and the screen say why. It is tried again, less
  and less often, and goes when the cab lets it.
- **Moved with the mouse or a key**: goes back to the real handle's place in
  half a second. **Moved by the cab itself** (a controller that springs back
  from "+1"): stays till the real handle comes to another position.
- **A helper at another player's train**: a control moves only when the real
  handle does.
- Controls the desk does not work are never touched.

A border has a margin to both sides (up to 1.5 % of the travel), so a
trembling potentiometer does not switch the control to and fro.

## The handle as it is drawn

Where a handle is drawn and which position it is in are two things. With
"The handle in the cab is drawn by the axis" the handle stands where the
axis is: every frame, by the value that came last, without smoothing,
between the valve's II and III too. The locomotive's DLL, the brakes and the
network get the fixed positions only, by the same steps as without it.

- **The places are the division's.** Where a position is on the axis, the
  handle is drawn exactly in it; between two it goes evenly from the one to
  the other. Mark the positions out first: "The desk's handle is now in:".
- **When it holds.** The handle is drawn by the axis while the cab's control
  is in the position the axis has it in, or on its way there. Otherwise it is
  drawn where the cab has it: the cab does not let it, the mouse holds it or
  has moved it, the cab moved it itself, the control waits on the move, the
  desk is unplugged, or the control was sent and has not moved for half a
  second.
- **Several assignments on one control**: the axis that works it now.
  Buttons have no place of their own and change nothing in the picture.
- It is set for each axis, apart from "Smoothly, between the positions too":
  that one says where the control really stands.
- It is only this game's picture: other players and saves have the position.

Off till it is switched on, and in files made before it. An axis is divided
evenly at first, and the detents of a real handle seldom are: drawn by such
an axis, the handle would stand beside its positions.

## The devices

On Windows the devices are read over HID directly, not through GLFW as the
gamepad is. GLFW reads the fixed DirectInput state, which has:

- 32 buttons, fewer than a button for each position of a controller and two
  valves needs;
- no way to tell two boards of the same make apart;
- zeros instead of "not known yet" till the first report: a valve would
  jump at the start.

HID adds no dependency (`hid.dll` and `cfgmgr32` are parts of Windows). It is
read on a thread that sleeps between reports; it is started only if there is
an assignment or the window is open. All axes, buttons and hats (four
buttons each) are read. Relative axes (encoders sent as wheels)
are two buttons, "+" and "-". Elsewhere than on Windows GLFW's joysticks are
used.

A device is known by its VID and PID; two of one make by the serial number,
without it by the socket.

## The file

`control_desks.json5` in the user data folder (`%LOCALAPPDATA%\openRTS`),
written by the window:

```json5
{
  format: 1,
  enabled: true,
  devices: [ { id: "2341:8037", name: "Desk", serial: "", path: "..." } ],
  assignments: [
    { role: "train_brake", device: "2341:8037", axis: "X", from: 0.02, to: 0.97, follow_axis: true },
    { role: "throttle", device: "2341:8037", button: "5", does: "at", position: "1" },
    { control: "S_LIGHT", label: "Cab light", device: "2341:8037", button: "9", does: "on_off" },
  ],
}
```

- `role` or `control` with `label`: what is worked; `cab`: only there.
- `axis` with `from`, `to`, `inverted`, `smooth`, `follow_axis`,
  `divisions`; or `button` with `does`: `at` (with `position`), `on_off`,
  `flip`, `up`, `down`.
- `follow_axis: true`: the handle is drawn by the axis; not there: it is not.
- A file that cannot be read is kept as `control_desks.json5.bad`.

## Code and tests

`viewer/src/desk_devices` reads the devices, `cab_hands` names a cab's
controls and moves them, `desk_controls` is the logic between the two (no
window, no Windows), `desk_window` the window, `desks` joins them.

`openrts.desk_controls` checks the logic with a scripted device. In the game
the same device is given by a file:

- `OPENRTS_TEST_DESK=<file>`: a device and what happens to it, by seconds
  (the format is in `desk_devices.hpp`); what the cab does goes to the log,
  `drawn` where the axis draws the handle.
- `OPENRTS_TEST_DESK_WINDOW=<role or control>`: the window open on it.
