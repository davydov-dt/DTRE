# ui

`local ui = require("@openrts/ui")`. Windows, panels, labels over the
picture, forms from the server and screens on cars, made of **RmlUi**
documents (RML and RCSS, like HTML and CSS). The client's; forms from the
server. All **built**, except where marked.

## The module

| Member | Signature | Side | What |
|---|---|---|---|
| `Open` | `(path: string, options: OpenOptions?) -> Document` | client | opens a document of the mod; 16 a mod (a server's mod: 8) |
| `Message` | `(text: string, kind: MessageKind?) -> ()` | client | a message to this player: `"box"`, `"hint"` or `"line"` (the default); 1024 bytes at most |
| `ShowTo` | `(player: Player, path: string, model: table?, options: ShowToOptions?) -> (Form?, string?)` | server | opens a form at a player; permission `players`; nil and why when he cannot take it |
| `Screen` | `(car: Car, name: string, options: ScreenOptions) -> Screen` | client | a document drawn on a car's image; 8 a mod |

`OpenOptions`: `Model?`, `Visible?`, `Kind?` (`"window"`, `"panel"`: no
title bar, `"hud"`: over the picture, takes no mouse), `Title?`, `Size?`
(`{ width, height }` in pixels).

`ShowToOptions`: `Title?`, `Closable?` (false: only the mod closes it),
`Size?`.

`ScreenOptions`: `Surface` (the image of the car's shape or its cab's to
draw over: `"screen.ace"`), `Document`, `Size?` (default 512 × 256),
`Rate?` (redraws a second at most, 0..240; 0: every frame), `Model?`.

## A document

| Member | What |
|---|---|
| `Id`, `Path` | |
| `Model` | a Luau table the document binds: `doc.Model.Speed = 72` redraws only what shows it |
| `Visible` | read and set |
| `On(event, handler)` | `-> Connection`: a click's handler by the name the markup calls; `"Closed"`: the player closed its window (hidden, not gone) |
| `GetElementById(id)` | `-> Element?` |
| `Show()`, `Hide()`, `Close()` | |
| `Draw(function(surface) … end)` | drawing by code over the document, kept until drawn anew; `nil`: none |
| `IsValid()` | |

An `Element`: `ElementId` (its `id="…"`), `InnerRml` (read and set),
`SetClass(name, on)`, `SetAttribute(name, value)` (never `on…`),
`Focus()`.

A `UiEvent` (what a click gives): `Name`, `Value` (its first argument as
text), `Number?` (the same as a number), `Values` (the document's fields:
input, select, textarea, by name). In the markup:
`data-event-click="name(value)"`.

```luau
local doc = ui.Open("ui/stats.rml", { Model = { Since = "", Stations = {} }, Visible = false })
doc:On("close", function(_e) doc:Hide() end)
```

## A form

A document the server opens at a player (`ui.ShowTo`). It lies in the
mod's `client/` or `shared/` and came with the mod's download.

| Member | What |
|---|---|
| `Id`, `Player`, `Path` | |
| `Model` | its changes this tick go to the player as one message |
| `OnEvent` | `Event<(string, { [string]: string }, string)>`: the click's name, the form's fields, its value |
| `Closed` | `Event<()>`: he closed it (the form is gone) |
| `Close()`, `IsValid()` | |

A player who leaves closes it. A player has at most 32 forms open; a
document and a model up to 256 KB each; a reply up to 64 fields of 4 KB, 20
replies a second.

## A screen on a car

| Member | What |
|---|---|
| `Id`, `Car`, `Name`, `Model` | |
| `On(event, handler)` | as a document's |
| `Draw(function(surface) … end)` | drawing over its document |
| `Close()`, `IsValid()` | |

Drawn at this player over the car's image `Surface` while the car is seen.
*Planned:* screens declared by a train plugin on the server, and the world
component `UiScreen`.

## The canvas: `Surface`

What a `Draw` function gets: the image's pixels, (0, 0) its top left; 1024
commands a drawing. Its members are plain functions: `s.DrawRect(…)`, not
`s:DrawRect(…)`. A font is a family loaded for the documents (Arial when
not).

| Member | What |
|---|---|
| `SetDrawColor(r, g, b, a?)` or `(colour)` | 0..255 each, or a `Colour` |
| `SetTextColor(…)` | the same for text |
| `Clear(…)` | the whole image in a colour |
| `DrawRect(x, y, w, h)`, `DrawOutlinedRect(x, y, w, h, thickness?)` | |
| `DrawLine(x0, y0, x1, y1, width?)` | |
| `DrawPoly(points)` | convex, 3..64 points `{ x, y, u?, v? }` |
| `DrawCircle(x, y, radius, thickness?)`, `DrawFilledCircle(x, y, radius)` | |
| `SetFont(family, size?, bold?, italic?)`, `SetTextPos(x, y)`, `DrawText(text, align?)` | align 0 left, 1 centred, 2 right |
| `SetMaterial(path)`, `NoTexture()` | an image in the mod's `client/` folder |
| `DrawTexturedRect(x, y, w, h)`, `DrawTexturedRectUV(…, u0, v0, u1, v1)`, `DrawTexturedRectRotated(x, y, w, h, degrees)` | rotated: x, y its centre |
| `SetScissor(x?, y?, w?, h?)` | none: everywhere again |

A `Colour` is `"#rgb"`, `"#rrggbb"`, `"#rrggbbaa"` or `vector(r, g, b)`
from 0 to 1.

## For every document

- The game's theme: `/openrts/theme.rcss`; fonts with Cyrillic.
- Texts through the mod's `tr`: `{{'key' | tr}}`.
- The mouse goes to the game's own windows first, then the documents, then
  the game.
- No code in documents: `on…` attributes are refused.
- Images by links: *planned*, behind the player's «Картинки из сети»; none
  are read now.
- A document's text wraps at the window's edge or scrolls, never runs past
  it.
