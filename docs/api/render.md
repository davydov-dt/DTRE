# render

`local render = require("@openrts/render")`. The client's. **Built**,
except a scene's camera drawn into a target (*planned*) and materials'
shaders (*planned*, see [shaders](shaders.md)).

Nothing here is sent over the network: each player's game draws its own.

## The module

| Member | Signature | What |
|---|---|---|
| `Light` | `(at: Object \| Component \| Car \| Vector, options: LightOptions?) -> LightHandle` | a point light without shadows; on an object or a car it moves with it and goes with the object |
| `Line` | `(from: Vector, to: Vector, colour: Colour?, seconds: number?) -> ()` | a debug line for so many real seconds (0: this frame) |
| `Text` | `(at: Vector, text: string, colour: Colour?, seconds: number?) -> ()` | a debug label |
| `Camera` | `Camera` | `Position: Vector`, `Forward`, `Up` (`vector`), `Fov` (vertical, degrees); nil before the first frame |
| `MaterialParam` | `(target: Object \| Component \| Car, name: "Colour" \| "Emission", value: (Colour \| number)?) -> ()` | an object's or a car's colours at this player |
| `PostEffect` | `(kind: "Grade" \| "Vignette" \| "Shader", options: PostEffectOptions?) -> PostEffectHandle` | the picture's colour after the tone curve |
| `Target` | `(name: string, options: TargetOptions?) -> Target` | an image of the mod's own, drawn by code and shown over models' images |

A `Colour` is `"#rgb"`, `"#rrggbb"`, `"#rrggbbaa"` or `vector(r, g, b)`
from 0 to 1.

## Lights

`LightOptions`: `Offset?` (local metres; on a car x right, y up, z its
front), `Colour?` (white), `Intensity?` (0..16, 1), `Range?` (m, 0.1..200,
10), `Enabled?` (true), `Seconds?` (gone by itself after so long; nil:
until `Destroy`).

A `LightHandle`: `Enabled`, `Colour`, `Intensity`, `Range`, `Offset`,
`Destroy()`. 64 at once a mod (a server's mod: 32).

```luau
local lamp = render.Light(car, { Offset = vector.create(1.6, 3.2, 0), Colour = "#ffaa00", Range = 8 })
util.Every(0.5, function() lamp.Enabled = not lamp.Enabled end)
```

## Debug lines and labels

4096 a frame a mod (a server's mod: 2048); the rest are not drawn.

## `MaterialParam`

- `"Colour"` multiplies its picture (0..16 each; a number is its grey).
- `"Emission"` adds light (0..64 each, linear).
- `nil` gives it back as made.
- Several mods on one thing: colours multiplied, emissions added.
- 64 objects and cars at once a mod (a server's mod: 32). Both renderers
  draw it.

## `PostEffect`

| Kind | Options |
|---|---|
| `"Grade"` | `Saturation` 0..2 (1), `Contrast` 0.5..2 (1), `Brightness` 0..4 (1), `Tint` 0..2 each (white) |
| `"Vignette"` | `Strength` 0..1 (0.5), `Radius` 0.2..1.5 (0.8: where the darkening starts), `Colour` (black) |
| `"Shader"` | `Shader` (its `.wgsl` file), `Params` (up to 4): see [shaders](shaders.md) |

The handle (`PostEffectHandle`) reads and sets the same options, with
`Enabled`, `Kind`, `Error` (a shader's: why it is not drawn; nil: drawn),
`Destroy()`, `IsValid()`.

- Grades multiply; the strongest vignette shows. 4 a mod.
- `"Grade"` and `"Vignette"` come only from mods the player installed (a
  server's mod gets an error), and only while his setting «Постэффекты
  модов: цвет и виньетка» is on (on by default).
- The picture must go through the tone curve: openRTS's renderer or HDR
  on.

## `Target`: images drawn by code

`TargetOptions`: `Size?` (`vector`, 512 × 512 by default, 2048 px each way
at most), `Rate?` (redraws a second at most while shown, 0..240; 0: every
frame). 8 a mod (a server's mod: 4).

| Member | What |
|---|---|
| `Id`, `Name`, `Size` | |
| `Visible` | read and set |
| `Draw(function(surface) … end)` | draws it with the canvas ([ui](ui.md#the-canvas-surface)); kept until drawn anew; nil: black |
| `ShowOn(on, surface)` | shows it over the image `surface` (`"screen.ace"`) of a car's model and its cab's, or of a world object's; 16 places at once |
| `Hide(on?, surface?)` | off that image; none: off every image of it; nothing: off everything |
| `Destroy()`, `IsValid()` | |

```luau
local board = render.Target("board", { Size = vector.create(512, 128), Rate = 2 })
board:Draw(function(s)
    s.Clear("#000000")
    s.SetTextColor("#ffcc00")
    s.SetFont("Arial", 48, true)
    s.SetTextPos(256, 40)
    s.DrawText("6001 Краснодар", 1)
end)
board:ShowOn(car, "screen.ace")
```

*Planned:* a scene's camera drawn into a target (a rear-view camera, a
station's CCTV): the player's choice, off by default, at most 512 × 512
and 10 times a second.
