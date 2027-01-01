# Controls

The full list of keys is in the game too: Esc → "Controls" (with a
search), and in the start menu's "Information" tab.

![Esc → "Controls": the layout choice, the search and the tabs "Driving", "On foot", "Camera", "Windows and maps", "Game"](../images/players/esc-controls-en.png)

## Two layouts

- **RTS** (the default): as in RTS, with the numeric keypad: the window
  Num0, lean out Num1, the car menu Num3.
- **openRTS**: for keyboards without a numeric keypad (laptops): the window
  "-", lean out "=", the car menu E (when nothing else is at hand) or "`".

The layout is chosen in the start menu ("Settings" → "Keys") or in the
game (Esc → "Controls"). Single keys cannot be reassigned yet.

## A cab with a DLL

A locomotive with a DLL (nearly every RTS train) is driven as in RTS:

- the cab's controls with the mouse: a click presses, the wheel moves a
  handle one position, a drag moves handles and blinds;
- the cab's keys are set by the train itself (its DLL); their list is in
  the train's description. A held key repeats with the same delay as in
  RTS;
- Alt: captions of the cab's controls.

## A train without a DLL

RTS cannot drive a train without a DLL. openRTS can, from the keyboard:

| Keys | Action |
|---|---|
| Home / End | throttle |
| Page Up / Page Down | reverser |
| `]` / `[` | driver's brake valve (395) |
| `.` / `,` | independent brake valve |
| K | EP brake on / off |
| Space (hold) | horn |
| B | whistle on / off |
| X (hold) | sand |
| P | pantographs down / up |
| Y / U | left / right doors (standing) |

## On foot

| Keys (RTS / openRTS) | Action |
|---|---|
| Arrows, Shift, End | walk, run, slower |
| Enter (openRTS: Enter or E) | a door, a window, the chair, a switch at hand |
| Ctrl+Enter (openRTS: Ctrl+Enter or Shift+E) | climb in, go out, go through, a ladder. From a platform at the height of the floor inside (up to half a metre lower or higher) just walk into an open door: no key |
| Num0 / "-" | open the window |
| Num1 / "=" | lean out of the window |
| Num3 / E or "`" | the car menu at the coupling or bogie under the cursor (outside) |
| Num2 / Shift+"`" | flashlight |
| Num/ / Shift+"=" | walk through the world's objects / collide again |
| Left click on a door | open or close it |

In the chair, Enter rises at the desk and sits back down, as in RTS.

## Camera

| Keys | Action |
|---|---|
| Right mouse button + mouse | look round |
| Side mouse button / Caps Lock | mouse lock: the view always follows the mouse, the dot in the middle works the cab's controls |
| Ctrl+wheel | smooth zoom |
| Num+ / Num− | field of view narrower / wider; Num* or Ctrl+0 back as it started |
| Ctrl+F | free camera / back into the cab |
| W A S D, Q / E | move the free camera, down / up |
| V | the camera follows the train |
| F3 | view from the first car, again from the last |

## Windows and the game

| Keys | Action |
|---|---|
| Esc | the menu |
| Shift+Esc | openRTS's panel and the DLL cab window |
| Pause / F1 | pause |
| F2 | quick save |
| Ctrl+Alt+F7 | the track map (Track control) |
| F4, F5, Ctrl+F5, Ctrl+F4, F6, F7, Ctrl+F7 | windows with information ([in the game](in-game.md)) |
| F11, F8 | the scenario's window and menu |
| Ctrl+F9 | the speed recorder's tape |
| Ctrl+Num5 / Ctrl+"`" | start or stop recording the tape, as in RTS |
| Num4 / Shift+"-" | the time on screen |
| Alt+Enter | full screen / a window |
| F10 | renderer: as in RTS / openRTS |
| Ctrl+F6 | save the view for a bug report |

## Network play

| Keys | Action |
|---|---|
| Tab | the chat's line; Enter sends it to everyone, `/л <nick> <text>` to one player |
| Forward side mouse button (hold) | talk on the radio (another key can be chosen in the chat's "Voice settings") |
| Right Ctrl (hold) | talk aloud: heard within 50 m |
| Delete | a call on the radio: a tone for those who would hear you |
| Shift+Delete | the radio's channel: train or station |

## Gamepad

Any gamepad (Xbox, DualShock, DualSense and others) works as the keyboard
and the mouse, so it drives any train, with a DLL too:

| Gamepad | Action |
|---|---|
| RT / LT | throttle (the keys A / D) |
| RB / LB | driver's brake valve (`;` / `'`) |
| D-pad ↑ / ↓ | independent brake valve |
| D-pad ← / → | reverser |
| Y, B, X | vigilance, horn, sand |
| A | the left mouse button |
| Right stick, left stick | the mouse (view or cursor), walking |
| View, Menu | mouse lock, the menu |

The gamepad is switched off in the settings ("Gamepad as the keyboard and
the mouse").

## A desk or a joystick of your own

A joystick, a wheel or a home-made desk works the cab's controls directly:
the handle in the cab stands where yours does. Sit in the cab, open Esc →
"Controls" → "Desks and joysticks", choose a control, press "Assign" and
move the handle from stop to stop. A handle that presses its own button in
every position is assigned with "A button for each position". More in
[Control desks and joysticks](../control-desk.md).

If you plug the desk in on the move and a handle stands elsewhere than in
the cab, the control waits; the screen says where to move the handle.

Real gauges and lamps can be driven by a program of your own:
[The cab for your own programs](../controls-api.md).

## How the controls differ from RTS

- **A layout for laptops** without a numeric keypad.
- **A train without a DLL can be driven** from the keyboard (RTS cannot).
- **Esc opens a menu** with saves, settings, the track map and the list of
  keys; openRTS's full panel is on Shift+Esc.
- **Doors open with a click** on them, in the cab and outside.
- **The mouse lock** (Caps Lock or a side button), mouse smoothing and
  head motion in the cab (0: as in RTS) can be set.
- **Hints at the bottom of the screen** say what can be pressed nearby: a
  door, a window, the chair. They can be switched off.
- **New windows:** the track profile (Ctrl+F4), the card (F4), the speed
  recorder tape (Ctrl+F9), the console (Ctrl+F2), sidings on F6.
- **A gamepad** works as the keyboard and the mouse.
- **A desk or a joystick of your own** works the cab's controls.
- The rest is as in RTS: the cab's keys from the DLL, Num0 / Num1 / Num3,
  F5 / F6 / F7, pause, the flashlight, the tape, the field of view
  Num+ / Num−.

Next: [how openRTS differs from RTS](differences.md).
