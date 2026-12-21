# util

`local util = require("@openrts/util")`. Both sides. All **built**.

| Member | Signature | What |
|---|---|---|
| `After` | `(seconds: number, handler: () -> ()) -> Timer` | calls `handler` once after so many seconds of game time |
| `Every` | `(seconds: number, handler: () -> ()) -> Timer` | calls it every so many seconds |
| `Log.Info`, `Log.Warn`, `Log.Error` | `(...any) -> ()` | a journal line `mod <id>: <text>` in `openrts.log` (the server's journal on the server) and the "Scripts" window |
| `Debug` | `(name: string, value: any) -> ()` | a live value shown in the "Scripts" window |
| `Json5.Encode` | `(value: any, options: { Json: boolean?, Indent: boolean? }?) -> string` | a value as JSON5 text |
| `Json5.Decode` | `(text: string) -> any` | JSON5 (or JSON) text as a value |
| `Units.KmhToMs`, `Units.MsToKmh` | `(number) -> number` | km/h ↔ m/s |
| `Units.AtmToMPa`, `Units.MPaToAtm` | `(number) -> number` | atm (kgf/cm²) ↔ MPa; 1 atm = 0.0980665 MPa |
| `ApiVersion` | `string` | the game's API version, `"1.0"` |

## Timers

- They run in the game's time and stand while it is paused: on the server
  in the mods' slot, on the client in the frame.
- `Every` never fires twice in one tick to catch up.
- A negative or NaN time is an error.
- `Timer:Cancel()` stops one; `Timer.Active` tells whether it still waits
  ([Timer](events-commands.md#timer)).

```luau
local t = util.Every(60, function()
    util.Log.Info("a game minute")
end)
-- later
t:Cancel()
```

## JSON5

- `Encode` sorts keys; a table with keys 1..n is an array, an empty table
  `[]`; `Vector` and `Location` become objects of their fields, a Luau
  `vector` an array. A cycle, a function or a userdata is an error.
- `Json = true` writes strict JSON; `Indent = true` two spaces.

## The log

A mod's lines are limited: 50 a second, 200 at once. Past that they are
not written, and one line tells how many were dropped. The "Scripts"
window keeps a mod's last 64 lines all the same.
