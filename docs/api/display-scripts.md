# Display scripts

A cab display (a screen of a modern locomotive) can be drawn by a Luau
script: `Script ( "x.luau" )` in the display's description. These scripts
**exist** apart from mods; they keep their own globals. How displays are
described: [Train displays](../train-displays.md).

## What the script defines

| Function | When |
|---|---|
| `Draw(display)` | every time the display is drawn |
| `Event(display, name, value)` | a click on the display |

20 ms a call at most.

## The `display` table (`DisplayHandle`)

| Member | What |
|---|---|
| `Width`, `Height` | pixels |
| `Name` | the display's name |
| `Car` | its car's place in the train, 1 first. It predates the rule "no indices in the API": when display scripts join the mods' API it becomes a car handle |
| `Get(name)` | the display's own value, else a built-in variable of the train (`display:Get("Speed")`, km/h) |
| `Set(name, value)` | sets the display's own value (a number, a string or a boolean) |

## The globals

| Global | What |
|---|---|
| `surface` | the canvas (`SurfaceLibrary`): `SetDrawColor`, `SetTextColor`, `DrawRect`, `DrawOutlinedRect`, `DrawLine`, `DrawPoly`, `DrawCircle`, `DrawFilledCircle`, `SetFont`, `SetTextPos`, `GetTextPos`, `DrawText`, `GetTextSize`, `SetMaterial`, `NoTexture`, `DrawTexturedRect`, `DrawTexturedRectUV`, `DrawTexturedRectRotated`, `SetScissor` |
| `CurTime()` | seconds |
| `TEXT_ALIGN_LEFT`, `TEXT_ALIGN_CENTER`, `TEXT_ALIGN_RIGHT` | `DrawText`'s alignments |

The canvas is the same as mods' `Draw` functions get
([ui](ui.md#the-canvas-surface)), with `GetTextPos` and `GetTextSize`
besides. Here a colour is a table `{ r, g, b, a? }` (0..255) or four
numbers.

```luau
function Draw(display)
    surface.SetDrawColor(0, 0, 0)
    surface.DrawRect(0, 0, display.Width, display.Height)
    surface.SetFont("Consolas", 24, true)
    surface.SetTextColor(0, 255, 0)
    surface.SetTextPos(display.Width / 2, 10)
    surface.DrawText(string.format("%.0f км/ч", display:Get("Speed")), TEXT_ALIGN_CENTER)
end
```

The variable names `Get` reads are listed in
[Train displays](../train-displays.md).
