# Train plugins

A train plugin is a locomotive's logic in Luau: its controls, gauges and
what it gives the physics, in the style of the native plugins' C
interface. **Built**, except where marked.

## Switching it on

The car's `.eng` names it:

```
EngExtended ( ORTSTrainPlugin ( "logic.luau" ) )
```

Without that line everything works as before. The file is read from the
train's folder; `require` takes the files beside it.

- **Where it runs:** in its locomotive's step where the train is driven:
  in single player, or a train run at the player's. On the server: with
  protocol v2's step 4 (*planned*).
- **One VM a plugin:** 8 MB of memory, 1 million operations a call, its
  start 50 million, 10 000 operations a step on average (Luau's safe
  points, counted: the same on any computer, see [limits](limits.md)).
  Over the budget it skips the step. On an error
  or a hang it stops, the keyboard drives the car, and the crew gets a
  message.
- A hot reload keeps the plugin's data (`OnSave`, `OnLoad`).
- The "Scripts" window has a section «Поездные плагины (Luau)».
- A plugin cannot throw switches or command other trains: it is the car's
  brain, not a dispatcher.

## What a plugin defines

Each is optional.

| Function | When |
|---|---|
| `OnInit()` | the locomotive starts |
| `OnStep(dt)` | every step (`StepRate` sub-steps when asked) |
| `OnSwitchRequest(name, from, to) -> boolean?` | a crew member asks to move a control; `false` refuses |
| `OnSwitched(name, previous)` | a control got there |
| `OnSave() -> any`, `OnLoad(data)` | a saved game and a hot reload |

## Its globals

| Global | What |
|---|---|
| `Cab` | the cab: `Cab:Switch(name) -> number` (a control's state by its `.sd` name), `Cab:SetSwitch(name, state)` (moves it, no request), `Cab:Display(name)` (a gauge or a lamp: `Value`, `State`, `Name`) |
| `Engine` | what it gives the physics this step, below |
| `Loco` | what the locomotive reads, read only, below |
| `Train` | the train wires: `Train:Wire(n) -> number` (as it was at the previous sub-step), `Train:SetWire(n, value)`; by their number on the train line, 64 wires, the plugin's own train |
| `Track` | `Track:Items(distance)`: signals, limits, platforms, mileposts, crossings ahead (`TrackItem`: `Kind`, `Distance`, `Aspect?`, `Limit?`, `Name?`); *planned*: an error until protocol v2's step 4 |
| `Sound` | `Sound:Post(trigger, inCab?)`: an SMS trigger; 64 a step |
| `StepRate` | sub-steps a second it asks for; 16 a step at most |
| `Param(name, fallback)` | a value of the `.eng`'s `EngineParameters` |
| `ShowMessage(text, kind?)` | a message to the train's crew; 5 a second |
| `Debug(name, value)` | a live value in the "Scripts" window |
| `print` | the journal |

### `Engine`: what it gives the physics

| Field | What |
|---|---|
| `Force` | N along the locomotive's front |
| `BrakeForce` | N, the dynamic brake |
| `TrainPipeRate` | atm/s: > 0 feeds, < 0 vents (RTS's air model) |
| `MainReservoirRate` | atm/s |
| `IndependentBrake` | atm, < 0 unchanged |
| `Equalising` | atm, < 0 none: the pressure the driver's valve holds; openRTS's air works the pipe by it, as by a DLL's |
| `EpValue` | atm, < 0 none |
| `Sanding` | 0 or 1 |
| `Pantographs` | bit n−1: pantograph n raised |
| `MainSwitch` | 0 open, 1 closed |
| `BrakeSystems` | 1 pipe, 2 EP, 4 second pipe |
| `Emergency` | |
| `Reverse` | the reverser: −1, 0, 1; *planned* |

### `Loco`: what it reads

`Time`, `Speed`, `Acceleration`, `BrakePipe`, `BrakeCylinder`,
`MainReservoir`, `Independent`, `LineVoltage`, `LineFrequency`, `Player`,
`Flipped`, `Master`; the locomotive: `Name`, `Kind` (`"electric"` or
`"diesel"`), `Engines`, `Axles`, `Mass`. `LineCurrent` is *planned*. Read
live every step.

Writing a read-only or unknown field is an error with the file and line;
an unknown control name fails at load and lists the cab's names.

```luau
-- logic.luau
local notch = 0

function OnSwitched(name: string, previous: number)
    if name == "THROTTLE" then
        notch = Cab:Switch("THROTTLE")
    end
end

function OnStep(dt: number)
    local on = Cab:Switch("MAIN_SWITCH") == 1
    Engine.MainSwitch = if on then 1 else 0
    Engine.Force = if on then notch * 20000 else 0
    Debug("notch", notch)
end
```

The control names here are made up; a cab's own are its `.sd` names. The
example `simple_loco` is a teaching plugin with a main switch, a
pantograph, a controller, a reverser, a train wire, a toy brake valve and a
compressor ([examples](examples.md)). It has no real traction or brake
model.

*Planned:* plugins on wagons, several plugins of a train talking only by
wires, plugins on the server's trains.
