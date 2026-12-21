# time

`local time = require("@openrts/time")`. Both sides; changes on the
server. All **built**.

| Member | Signature | Side | What |
|---|---|---|---|
| `Now` | `() -> number` | both | seconds of game time since the session began |
| `TimeOfDay` | `() -> number` | both | seconds since midnight |
| `Paused` | `boolean` | both | the game is paused |
| `Speed` | `number`, 1..3600 | both | the clock's pace |
| `Step` | `Event<(number)>` | server | every tick, its length in game seconds |
| `Frame` | `Event<(number)>` | client | every drawn frame, its length in real seconds |
| `PauseChanged` | `Event<(boolean)>` | both | the pause switched |
| `SetTimeOfDay` | `(seconds: number) -> Command<nil>` | server | sets the time; phase 1; permission `time` |
| `SetSpeed` | `(speed: number) -> Command<nil>` | server | sets the pace; phase 1; permission `time` |
| `SetPaused` | `(paused: boolean) -> Command<nil>` | server | pauses or resumes; phase 1; permission `time` |

- On the client `Now` and `TimeOfDay` are the server's clock as the
  client estimates it.
- In single player a pause by the menu or by loading is a pause for mods
  too. A change the player makes (Pause, the panel's clock) wins over a
  mod's command in the same frame.
- The commands do what the server console's `time`, `speed` and `pause`
  do.

```luau
local time = require("@openrts/time")
time.Step:Connect(function(dt: number)
    if time.TimeOfDay() > 22 * 3600 and time.Speed == 1 then
        time.SetSpeed(10)
    end
end)
```

The example `day_clock` does this fully ([examples](examples.md)).
