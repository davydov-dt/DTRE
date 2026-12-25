# Train displays (RmlUi)

Status (2026-12-14): built. A car's shape names displays in its side file
`<shape>.s.openrts`. A display is a document in RML and RCSS
([RmlUi](https://github.com/mikke89/RmlUi), MIT), a drawing made by code
(a Luau script or a DLL, as Garry's Mod's `surface`), or both on one
image. It is put on the car over one of the shape's images, over a part
of one, or on a plane of its own. It can be a destination board on the
body or a screen in the cab, with buttons the player clicks. A locomotive
DLL sets its variables, lists and drawings through openRTS's extension of
`ts.h` (`include/openrts/dllhost/openrts_ts.h`). The plan this follows is
`scripting.md`, "Windows and screens: RmlUi".

## What a display is

- **Where it lies.** Four ways, chosen by its entries:
  - over every primitive of the shape that draws its image (`Image` alone):
    the whole image is the display;
  - over a part of the image (`Image` and `Rect`): the rest of the image
    stays as painted; the model is not touched;
  - on a plane of its own (`Plane`), by its corners in the shape's
    coordinates, moving with a node of the shape if `Matrix` names one.
- **On the body and in the cab.** It works the same in the car's own
  shape and in its 3-D cab's shape (the cab's `.s` file and its
  `.s.openrts` beside it).
- **One per car.** Each car draws its own copy, so a board can show that
  car's number and a DLL can send each car its own text.
- **A document, a drawing, or both.** RML and RCSS hold no code. A
  document shows data through RmlUi's data bindings (`{{Destination}}`,
  `data-if`, `data-for`). The data are built-in variables, the display's
  own values and what a DLL or the display's script sets. The drawing
  (the canvas, below) is drawn over the document into the same image.

## Declaring one

In the shape's side file, `<shape>.s.openrts` (the same file the inspector
and the cargo points use; `inspector.md`, `cargo.md`). A mod in
`MODS_OPENRTS` can bring it, with the shape left untouched:

```text
OpenRTSShapeOverride ( 1
	Display ( "Board"
		Image ( "zdsPass_board.ace" )
		Document ( "displays/board.rml" )
		Size ( 512 128 ) Rate ( 2 ) Samples ( 1 ) Glow ( 1 )
		Font ( "displays/DejaVuSans.ttf" )
		Value ( "Destination" "Київ — Харків" )
	)
	Display ( "Screen"
		Image ( "PULTN1.ace" )
		Rect ( 1440 1040 240 176 )
		Document ( "displays/screen.rml" )
		Script ( "displays/screen.luau" )
		Size ( 480 352 ) Rate ( 30 )
	)
	Display ( "Tablet"
		Plane ( -0.62 3.72 7.45  -0.17 3.72 7.45  -0.17 3.47 7.45 )
		Matrix ( "TABLVERH" )
		Script ( "displays/tablet.luau" )
		Size ( 480 266 )
	)
)
```

| Entry | Meaning |
|---|---|
| `Display ( "name" ... )` | the display's name; a DLL addresses it by it (case not minded) |
| `Image ( "file.ace" )` | the image it is drawn over, a file name as the shape gives it (case not minded) |
| `Rect ( x y w h )` | only a part of that image: its left, top, width and height in the image's pixels |
| `RectUV ( u v w h )` | the same part in 0..1 of the image (for an image whose size may change) |
| `Plane ( x y z  x y z  x y z )` | a plane of its own instead of an image: its top left, top right and bottom right corners in the shape's metres (also written `Plane ( TopLeft ( x y z ) TopRight ( x y z ) BottomRight ( x y z ) )`) |
| `Matrix ( "node" )` | the shape's node (matrix) the plane moves with, as a screen on a door or a turning arm; the corners are given at the shape's rest |
| `Offset ( m )` | how far the plane is lifted towards the eye, 0..0.5 m (0.001 without it), so it does not flicker against the surface it lies on |
| `Document ( "file.rml" )` | its document, from the shape's folder; a leading `/` is the game's root; may be left out when a script or a DLL draws it |
| `Script ( "file.luau" )` | a Luau script drawing on it (the canvas, below), from the shape's folder |
| `Size ( w h )` | its pixels; without it, the part's pixels for a `Rect`, else 512 × 256 |
| `Rate ( n )` | redraws a second at most (30 without it) |
| `Samples ( 1 \| 4 )` | its edges' smoothing (4 without it) |
| `Glow ( 0 \| 1 )` | 1: its own light, bright at night as a screen (the default); 0: lit by the scene as the texture was |
| `Font ( "file.ttf" )` | a font the document uses, from the shape's folder; any number of them |
| `Value ( "key" "start" )` | a variable of its own with its start value; a DLL or the script may change it |

A display needs `Image` or `Plane`. A shape may have several displays,
each over its own image, its own part of one, or its own plane.

### Over a part of an image

`Rect` keeps the model as it is: the display covers only that part of the
image, wherever the shape's faces use it. Coordinates are the image's
pixels, as an image editor shows them (x right, y down from the top left).

- **Glowing** (`Glow ( 1 )`): the part is drawn again over the faces after
  the scene, sharp, and glows as a screen; the rest of the image stays
  lit as painted.
- **Lit** (`Glow ( 0 )`): the display is drawn into a copy of the image
  (the part's own pixels under it as its background), so a plate or a
  painted number is lit and shaded as the rest of the car. The copy takes
  the whole image's memory for each car.
- **Where it is:** the journal tells, for a part, the `Plane` with the
  same corners (`displays: the part of the image for display '...' lies
  at Plane ( ... )`), so moving it to a plane of its own later needs no
  3-D editor.

### On a plane of its own

`Plane` puts the display on a rectangle of its own: the fourth corner is
top left + bottom right − top right. The display's top left pixel is at
the top left corner. It is drawn after the cab and over the smoothing
(DLAA, TAA), so its letters stay sharp. `Offset` lifts it towards the eye,
which does not shift it on the screen. With `Matrix` it moves as that
node does (an arm, a door, a turning screen); the corners are where the
plane is with the shape at rest.

## The document

A document's body binds the data model `model`:

```html
<rml>
<head>
	<link type="text/rcss" href="board.rcss"/>
</head>
<body data-model="model">
	<img src="../zdsPass_board.ace"/>
	<div class="board">{{Destination}} · {{Time}} · {{Speed | format(0)}} км/ч</div>
	<div data-for="station : Stations">{{station.Name}} {{station.Km | format(1)}}</div>
	<div class="button" data-event-click="horn(1)">Тифон</div>
</body>
</rml>
```

- **Paths** in a document (`href`, `src`) start from the document's folder.
  A leading `/` is the game's root.
- **Images:** `.ace`, `.png`, `.bmp`, `.tga`, `.jpg`. The image the display
  covers can be the document's background, so the board's frame and
  surroundings stay as the author painted them.
- **Fonts:** Windows' Arial, Consolas, Segoe UI and Times New Roman are
  loaded for every document (regular and bold; Arial also italic). Others
  come from `Font ( ... )`. Cyrillic, Ukrainian letters and other scripts
  are drawn as the font has them.
- **Size:** RCSS pixels are the display's pixels. A body of the display's
  size (`width: 512px; height: 128px`) fills the image.

**Built-in variables** (the display's own `Value` of the same name wins).
They need no DLL; the train's are the same on each of its cars, the car's
are each car's own:

| Variable | Value | Unit |
|---|---|---|
| `Train` | the train's name | text |
| `Speed` | its speed | km/h |
| `Time` | the time of day, `HH:MM` | text |
| `Hours`, `Minutes`, `Seconds` | the time of day | numbers |
| `Date` | the computer's date, `DD.MM.YYYY` | text |
| `Day`, `Month`, `Year` | the computer's date | numbers |
| `Car` | the car's place in the train, from 1 | number |
| `Cars` | the train's cars | number |
| `CarName` | the car's file name (`.eng`/`.wag` without it) | text |
| `CarKind` | `engine`, `passenger`, `freight`, `tender` or empty | text |
| `CarUid` | the car's UiD in the consist | number |
| `Pipe` | the brake pipe's pressure | kgf/cm², to 0.01 |
| `Cylinder` | the brake cylinder's | kgf/cm², to 0.01 |
| `Auxiliary` | the auxiliary reservoir's | kgf/cm², to 0.01 |
| `MainReservoir` | the main reservoir's (0 in a car without one) | kgf/cm², to 0.01 |
| `Equalising` | the equalising reservoir's (0 where there is none) | kgf/cm², to 0.01 |
| `LineVoltage` | the voltage at the car's pantograph or line | V |
| `LineCurrent` | the current it draws | A |
| `Gradient` | the slope under the car, up positive | ‰, to 0.1 |
| `Load` | the cargo's fill | %, 0..100 |
| `LoadMass` | the cargo's mass | t, to 0.1 |
| `DoorsLeft`, `DoorsRight` | how far the doors of that side are open | 0..1 |
| `Limit` | the speed limit where the train is (0: none known) | km/h |
| `LimitAhead`, `LimitAheadDistance` | the next different limit and how far it is (0: none) | km/h, m |
| `Signal` | a signal ahead is known | yes / no |
| `SignalColour` | its colour: `red`, `yellow`, `green`, `white`, `blue` or empty; its top light as the signal is drawn (a flashing yellow `CLEAR_2` is `yellow`), `red` at a stop aspect and `white` at a call-on one (by its aspect until 2026-12-21) | text |
| `SignalDistance`, `SignalSpeed` | how far it is, the speed it allows (0: none given) | m, km/h |
| `CabSignal` | the cab signal (АЛСН): `К`, `КЖ`, `Ж`, `З`, `Б` or empty while it is off; the player's train | text |
| `CabSignalCode` | the same as the DLL's `Cabin::Signal` aspect 0..7, 8 while off | number |
| `Station`, `StationDistance` | the next station on the train's way and how far it is | text, m |
| `Km`, `Picket`, `Ordinate` | the leading end's kilometre, picket (1..10) and both as km (to 1 m) | numbers |

`Km` and `Picket` come from the route's kilometre posts; where there is
none within 5 km behind, the player's train has the КЛУБ's coordinate
from its DLL's feed. A built-in variable changes the document only when
its value changes (pressures to 0.01, so a gauge's noise does not redraw
it).

Numbers are formatted in the document: `{{Speed | format(0)}}` shows
72, `{{Speed | format(1)}}` 72.4.

**Lists and yes / no:** a list (`data-for="item : Stations"`) a DLL fills
item by item (below); a yes / no (`data-if="Lit"`, `data-class-on="Lit"`)
a DLL or a script sets. A list may hold up to 256 items.

## Buttons

An element with `data-event-click="name(value)"` (or `data-event-mousedown`)
is a button. The player clicks it with the mouse in the cab:

- the cursor's ray hits the display (its plane, or the faces of its image
  or part), the hit's point becomes the document's pixel, and RmlUi gets
  the mouse there: `:hover` and `:active` styles work, and a button under
  the cursor takes the click instead of the cab's control behind it;
- the click goes to the display's script (its `Event`), and the step after
  it to the car's DLL (`OpenRTS_NextDisplayEvent`, below), with the
  button's name, its value as text and as a number, and the car;
- only the player's real mouse makes clicks; nothing in the game makes
  them up. For automated checks, `--capture-display-click
  <display>:<x>:<y>` clicks that pixel of the display of the engineer's
  car ten seconds before `--capture-at` (a capture run only), and the
  journal says so;
- clicks reach the DLLs of the player's own train only (single player and
  the train the player's computer runs); in a network game a server's
  train does not get them yet.

## The canvas: drawing by code

Besides the document, a display can be drawn by code, as Garry's Mod's
`surface` library draws: rectangles, lines, polygons, circles, texts,
pictures. Coordinates are the display's pixels (its `Size`), x right, y
down. The drawing goes into the same image after the document: first the
DLL's drawing, then the script's. A display needs no document for it.

| Command (Luau `surface.`) | DLL (`OpenRTS_...`) | Does |
|---|---|---|
| `SetDrawColor(r, g, b [, a])` or `({r=, g=, b=, a=})` | `SetDrawColor` | the colour of what is drawn next, 0..255 |
| `DrawRect(x, y, w, h)` | `DrawRect` | a filled rectangle (with the material, if one is set) |
| `DrawOutlinedRect(x, y, w, h [, thickness])` | `DrawOutlinedRect` | its frame |
| `DrawLine(x0, y0, x1, y1 [, width])` | `DrawLine` | a line |
| `DrawPoly({{x, y, u, v}, ...})` | `DrawPoly` | a convex polygon, 3..64 points |
| `DrawCircle(x, y, r [, thickness])` | `DrawCircle(.., thickness)` | a ring |
| `DrawFilledCircle(x, y, r)` | `DrawCircle(.., 0)` | a disc |
| `SetTextColor(r, g, b [, a])` | `SetTextColor` | the texts' colour |
| `SetFont(family [, size, bold, italic])` | `SetFont` | the texts' font: a family loaded for the documents (Arial when not) |
| `SetTextPos(x, y)`, `GetTextPos()` | `SetTextPos` | where the next text starts (its top left) |
| `DrawText(text [, align])` | `DrawText(.., align)` | a text in UTF-8; `TEXT_ALIGN_LEFT` (the next one goes on after it), `_CENTER`, `_RIGHT` |
| `GetTextSize(text)` | none | its width and height in the current font |
| `SetMaterial(path)`, `NoTexture()` | `SetMaterial` | a picture for the rectangles and polygons (from the shape's folder, `/` the root); none |
| `DrawTexturedRect(x, y, w, h)` | `DrawTexturedRect` | the picture in a rectangle |
| `DrawTexturedRectUV(x, y, w, h, u0, v0, u1, v1)` | `DrawTexturedRectUV` | a part of the picture |
| `DrawTexturedRectRotated(x, y, w, h, degrees)` | `DrawTexturedRectRotated` | turned about its centre x y, counter-clockwise (a needle) |
| `SetScissor(x, y, w, h)`, `SetScissor()` | `SetScissor`, `ClearScissor` | only that rectangle is drawn in; off |

**Limits:** 1024 commands a drawing (a script's further ones are left out,
the journal tells once; a DLL's are refused), texts of 512 bytes, 64
points a polygon, coordinates within ±16384 pixels. A command with wrong
values is skipped.

### From a Luau script

`Script ( "file.luau" )` names it. The script's `Draw(display)` is called
whenever the display is redrawn (at its `Rate`). Its globals:

- `surface` (the commands above), `CurTime()` (seconds since the displays
  started, real time, with fractions), `TEXT_ALIGN_LEFT`, `_CENTER`,
  `_RIGHT`; Luau's `math`, `string`, `table`;
- `display.Width`, `display.Height`, `display.Name`, `display.Car`;
- `display:Get(name)`: the display's own value, else the built-in variable
  (`display:Get("Speed")`); `display:Set(name, value)`: sets its own value
  (a number, a text or a yes / no), which its document shows;
- `Event(display, name, value)`, if the script has it: the player's click
  on a button of its document (it draws nothing there; `Draw` does).

The script runs sandboxed (no files, no `require`; Luau's `os` only tells
the time) under the displays' budget of operations: 200 000 a call of
`Draw` or `Event`, counted and so the same on every computer (a display
with a scale of 80 ticks takes about 600; `scripting.md`, "Budgets"). One
that errs or runs over stops, and the journal tells why. Its variables are kept between calls (a counter, a
ticker's place).

A ticker and a button's counter:

```lua
-- displays/screen.luau
local pressed = 0

function Event(display, name, value)
    if name == "horn" then pressed += 1 end
end

function Draw(display)
    display:Set("Pressed", pressed)
    local w, h = display.Width, display.Height
    surface.SetDrawColor(0, 40, 16, 255)
    surface.DrawRect(0, h - 36, w, 36)
    surface.SetFont("Consolas", 24, true)
    surface.SetTextColor(255, 210, 60)
    local text = "Строка бежит · поезд " .. tostring(display:Get("Train"))
    local tw = surface.GetTextSize(text)
    surface.SetScissor(0, h - 36, w, 36)
    surface.SetTextPos(w - ((CurTime() * 80) % (w + tw)), h - 34)
    surface.DrawText(text)
    surface.SetScissor()
end
```

### From a DLL

The DLL draws between `OpenRTS_CanvasBegin` and `OpenRTS_CanvasEnd`; End
sends the drawing, which stays on the display until the DLL sends the next
one (a moving one: each `Run`). The header's inline functions give the
commands their names:

```c
#include "openrts_ts.h"

static OpenRTS_TS ext;
static float shift;

void __cdecl Run(Locomotive* loco, ...) {
    if (!ext.CanvasBegin || !ext.CanvasBegin(loco, OPENRTS_DISPLAY_CAR, "Screen")) return;
    shift = shift > 480.0f ? -300.0f : shift + 2.0f;
    OpenRTS_SetDrawColor(&ext, loco, 0, 40, 16, 255);
    OpenRTS_DrawRect(&ext, loco, 0, 316, 480, 36);
    OpenRTS_SetScissor(&ext, loco, 0, 316, 480, 36);
    OpenRTS_SetFont(&ext, loco, "Consolas", 24, 1, 0);
    OpenRTS_SetTextColor(&ext, loco, 255, 210, 60, 255);
    OpenRTS_SetTextPos(&ext, loco, 480.0f - shift, 318);
    OpenRTS_DrawText(&ext, loco, u8"Строка бежит", 0);
    OpenRTS_ClearScissor(&ext, loco);
    ext.CanvasEnd(loco);
}
```

A DLL has no fonts, so no `GetTextSize`: centre or right-align a text with
`DrawText`'s alignment instead. A car sends up to 32 drawings a step (a
new one of the same display in the same step replaces it).

## Values from a DLL

`include/openrts/dllhost/openrts_ts.h` is a C header with no other
dependencies, for C or C++, x86 or x64. A DLL author may copy it into the
DLL's sources. The DLL finds the functions as it finds RTS's own host
functions: `GetProcAddress` on the program's module. `rts1.exe` has none of
them. A DLL that checks for `NULL` runs in RTS as before and shows its
displays only in openRTS.

```c
#include "openrts_ts.h"

static OpenRTS_TS ext;

void __cdecl Init(Locomotive* loco, ...) {
    OpenRTS_LoadTS(&ext);
}

void __cdecl Run(Locomotive* loco, ...) {
    if (ext.SetDisplayTextW)
        ext.SetDisplayTextW(loco, OPENRTS_DISPLAY_TRAIN, L"Board", L"Destination", L"Київ — Харків");
    if (ext.SetDisplayNumber)
        ext.SetDisplayNumber(loco, OPENRTS_DISPLAY_CAR, "Screen", "Pressure", brake_pipe);
    if (ext.SetDisplayListSize) {   /* version 2 */
        ext.SetDisplayListSize(loco, OPENRTS_DISPLAY_CAR, "Screen", "Stations", 2);
        ext.SetDisplayListText(loco, OPENRTS_DISPLAY_CAR, "Screen", "Stations", 0, "Name", u8"Ильская");
        ext.SetDisplayListNumber(loco, OPENRTS_DISPLAY_CAR, "Screen", "Stations", 0, "Km", 52.4);
    }
    OpenRTS_DisplayEvent click;
    while (ext.NextDisplayEvent && ext.NextDisplayEvent(loco, OPENRTS_DISPLAY_CAR, &click)) {
        if (strcmp(click.event, "horn") == 0) horn_pressed = 1;
    }
}
```

| Function | Version | Sets |
|---|---|---|
| `OpenRTS_ExtensionVersion()` | 1 | answers the extension's version (`OPENRTS_TS_EXTENSION`, now 2) |
| `OpenRTS_SetDisplayText(loco, scope, display, variable, utf8)` | 1 | a text in UTF-8 |
| `OpenRTS_SetDisplayTextW(loco, scope, display, variable, text)` | 1 | a text in UTF-16, as RTS's own names are |
| `OpenRTS_SetDisplayNumber(loco, scope, display, variable, value)` | 1 | a number |
| `OpenRTS_SetDisplayBool(loco, scope, display, variable, value)` | 2 | a yes / no (`data-if`, `data-class-on`) |
| `OpenRTS_SetDisplayImage(loco, scope, display, variable, path)` | 2 | a picture's path for `<img data-attr-src="Variable"/>`, from the document's folder |
| `OpenRTS_SetDisplayListSize(loco, scope, display, list, size)` | 2 | a list's length, 0..256 |
| `OpenRTS_SetDisplayListText(loco, scope, display, list, index, field, utf8)` | 2 | an item's field as text (`field` NULL or "": the item itself) |
| `OpenRTS_SetDisplayListNumber(loco, scope, display, list, index, field, value)` | 2 | an item's field as a number |
| `OpenRTS_CanvasBegin(loco, scope, display)`, `OpenRTS_CanvasCommand(loco, op, values, count, utf8)`, `OpenRTS_CanvasEnd(loco)` | 2 | a drawing (the canvas, above) |
| `OpenRTS_NextDisplayEvent(loco, scope, event)` | 2 | the next click of the player's on a button; 0 when none is left |

- **The car:** `loco` is the Locomotive the DLL was given (`Init`, `Run`),
  an auxiliary DLL's or a cab's alike.
- **The scope:** `OPENRTS_DISPLAY_CAR` sets the displays of the DLL's own
  car, its body and its cab. `OPENRTS_DISPLAY_TRAIN` sets them on every car
  of its train (a destination shown on all of them). For the clicks, it
  takes those of its own car or of its whole train.
- **Names:** the display's as `Display ( "name" )` gives it (case not
  minded), the variable's as the document uses it (case minded). Up to 64
  characters each, a text up to 4096. A car keeps up to 1024 values
  (list items included).
- **Kept:** a value stays until it is set again, also before the display
  is first drawn. Setting the same value every step costs nothing more:
  only a change reaches the document.
- **New variables:** a variable the display did not declare (no `Value`)
  works too. The display's data model is made anew with it.
- **Clicks:** `OpenRTS_DisplayEvent` holds the display's name (lower
  case), the button's (`event`), its value as text and as a number, and
  the car (its place in the consist, 0 first). The clicks of a step are
  there during the next one and dropped after it; up to 64 a car a step.
- **The answer:** 1 when taken, 0 when not (an unknown locomotive, a name
  missing, a list index out of range, a drawing past its limits).

## Changing the files while playing

A display's files (`.s.openrts`, documents, styles, scripts) are read anew:

- by the developer panel's button "Read the train displays anew
  (documents, styles, scripts)";
- by itself, once a second, when the panel's "Read the train displays
  anew when their files change" is on or the game was started with
  `--watch-displays`; the journal says `displays: their files changed,
  read anew`.

Every display is made again; the DLL's values and drawings are kept, a
script starts afresh.

## Cost and advice

- **Memory:** a display takes width × height × 4 bytes, a third more for
  its mipmaps, and with `Samples ( 4 )` four times width × height × 4 more
  while it draws. A 512 × 128 board is about 0.35 MB; a 1024 × 1024 display
  with smoothing about 21 MB. Each car has its own copy.
- **Give it a small image of its own, or a part.** A display over a whole
  image replaces it. Over a car's 4096 × 4096 livery it costs 85 MB a car
  and redraws the livery's pixels too. A glowing `Rect` or a `Plane`
  takes only its own `Size`; a lit `Rect` (`Glow ( 0 )`) takes a copy of
  the whole image a car as well.
- **Rate:** a board whose text changes once a minute needs `Rate ( 1 )`
  or less; a speed readout 5–10; a ticker 30. A display is redrawn at its
  rate while it is seen, changed or not; its script runs at that rate.
- **Only what is seen:** a display is drawn while its car is drawn. Its
  copy is freed after about 600 frames unseen and made again when the car
  comes back into view.
- **Glow:** a screen or a lit board keeps `Glow ( 1 )`. A painted plate,
  number or poster takes `Glow ( 0 )`, so it is lit and shaded as the car.

## In a network game

The built-in variables and the displays' own `Value` start values are the
same on every computer; scripts run on each. A DLL's values and drawings
are shown on the computer where that DLL runs (the train's host). The
others see the start values until the DLL values travel with the train's
state (protocol v2, step 3; `net-protocol-v2.md`). Clicks reach the DLLs
of the train the player's computer runs.

## Journal

The game's journal (`openrts.log`) says, in the game's language:
- `displays: '<name>' of car <n> on '<shape>', <w>x<h>` for each display
  made (the first 20), and for a part of an image the `Plane` it lies at;
- `displays: '<shape>' has no image '<file>' ...`, `... no matrix ...`:
  a display that names what the shape lacks;
- `displays: script: <file>:<line>: <error>`: a script that failed or ran
  over its time (it stops);
- `the engineer clicks the display '<name>' at <x>, <y> with the mouse`
  and `displays: '<name>' of car <n>: button '<event>' (<value>)`;
- RmlUi's own warnings and errors (`displays: ...`, the first 40): a
  document or a font not loaded, an RCSS error, an unknown variable;
- `displays: RmlUi did not start` or `displays: their drawing on the GPU
  did not start` when displays cannot be drawn at all (no WebGPU).

The developer panel shows how many displays are alive and how many were
drawn in the last frame.

## As built

- `formats/src/shape_override.cpp`: `Display ( ... )` read and written,
  with `Rect`, `RectUV`, `Plane`, `Matrix`, `Offset`, `Script`
  (`tests/shape_text_test.cpp`).
- `include/openrts/formats/display_canvas.hpp`: the canvas's commands and
  limits, shared by the viewer and the DLL host;
  `viewer/src/display_canvas.cpp`: the commands into triangles and texts;
  `viewer/src/display_script.cpp`: the Luau `surface`, `CurTime`,
  `display` (`tests/display_canvas_test.cpp`, without a GPU).
- `viewer/src/rml_render.cpp`: RmlUi's render interface on WebGPU, into
  RGBA8 images with premultiplied alpha, optional 4× smoothing and
  mipmaps; a lit part drawn into a copy of its image.
- `viewer/src/train_displays.cpp`: the displays' copies by car, their
  placing (image, part, plane), data models, built-in variables, lists,
  buttons, the mouse's ray, scripts, files from the game's file system,
  fonts, redraws by rate, reading anew.
- `renderer/src/screen_quads.cpp`, `renderer/shaders/screens/composite.wgsl`:
  parts and planes drawn after the cab, sharp over the smoothing.
- `viewer/src/train_view.cpp`: the built-in variables' values, the
  displays put over the body's and the cab's images, the mouse in the cab,
  DLL values and drawings by car, clicks to the DLLs.
- `dllhost/src/exports.cpp`, `host.cpp`: the extension's functions, the
  values, lists, drawings kept by car and sent every step
  (`CarOutput::display_variables`, `display_canvases`), the clicks from
  `StepRequest::display_events` (DLL host protocol 27;
  `tests/dllhost_test.cpp`, `dllhost/test/fake_loco.cpp`).

## Not yet

- Luau mods setting displays (`doc.Model`) and a train's module's
  `ui.Screen`: `scripting.md`.
- Displays on the world's objects (a station's departure board).
- DLL values and drawings over the network, clicks for a server's trains
  (above).
- A glowing part or a plane is drawn over translucent glass and fog in
  front of it; a lit plane (`Glow ( 0 )`) takes the scene's light, not the
  cab's lamps.
- `Date` is the computer's: the game has no calendar of its own.
