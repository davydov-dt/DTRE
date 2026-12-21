# sound

`local sound = require("@openrts/sound")`. The client's. All **built**.
Files come from the mod's folders (as `ui.Open`'s paths) and play through
the game's mixer.

| Member | Signature | What |
|---|---|---|
| `At` | `(target: Car, path: string, options: SoundOptions?) -> (SoundHandle?, string?)` | a sound that follows a car |
| `AtPoint` | `(point: Vector, path: string, options: SoundOptions?) -> (SoundHandle?, string?)` | a sound at a place |
| `Play` | `(path: string, options: SoundOptions?) -> (SoundHandle?, string?)` | a 2D sound |

Each gives nil and why when it does not play (the sound is off, no such
file).

`SoundOptions`: `Volume?` (0..4, 1), `Loop?`, `Range?` (m it is heard to,
0..10000; 0: 200 m).

A `SoundHandle`: `Id`, `Playing`, `Volume` (read and set), `Stop()`,
`IsValid()`.

A mod has at most 32 sounds playing (a server's mod: 16); the oldest stops
when one more starts.

```luau
local bell, why = sound.AtPoint(crossing, "sounds/bell.wav", { Loop = true, Range = 300 })
if not bell then util.Log.Warn(why) end
```
