# A mod's life

## The two sides

- **The server** is whoever runs the world: the openRTS server in a
  network game, the game itself in single player.
- **The client** is what the player sees and touches.

Each side has a Luau state of its own, in single player too, where both
run in one program but apart. They share no tables or globals and talk only
through [net](net.md), with the same checks and packing as over the
network. `SERVER` and `CLIENT` tell a file where it runs; `shared/` and
`components/` load on both sides.

## Loading

On each side:

1. The world is loaded: the route, the trains, the scenes.
2. For each mod in the load order: `shared/main.luau`, then its components
   (`components/*.luau`), then `server/main.luau` or `client/main.luau`. A
   main file connects events, starts timers, opens documents and makes
   commands (applied in the first tick). It may run up to 1 s.
3. The components on objects and cars get their fields and `Start`.
4. Then the tick (the server) or the frame (the client).
5. A player joins: `players.Joined` on the server; his game downloads the
   server's mods' client parts and loads them.
6. A saved game: `storage.Save` and the components' `Save` go into it.
7. The end: `MOD.Unloading`.

## Reading and changing: snapshot and commands

A server mod reads a **snapshot**: the world as it was at the end of the
previous tick. It never writes the simulation's state directly. A call
that changes it gives back a **command** ([Command](events-commands.md)):

- the command is applied in its phase of the current tick;
- it is checked for rights, staleness and conflicts, like a console's;
- `Command.Finished` fires at the next tick's mods' slot with the result,
  or with the refusal and its reason.

```luau
local command = time.SetSpeed(10)
command.Finished:Once(function(ok: boolean, reason: string?)
    if not ok then
        util.Log.Warn("not set: " .. (reason or ""))
    end
end)
```

Until the next tick a read gives the snapshot, so a value you just asked
to change still reads as before.

The phases of a server tick, as the pages name them in the "Phase" notes:

| Phase | What happens there |
|---|---|
| 1, inputs | first the mods' slot (below); then the commands on objects, time, weather and the trains' controls |
| 2, trains | each train is computed: its DLLs, train plugins, car components' `Tick`, physics |
| 3, contacts | contacts between trains, couplings, cuts, trains placed and removed |
| 4, infrastructure | switches, signals, routes, segments, occupancy |
| 5, outputs | what goes to the players: fields, `net` events, forms |

**The mods' slot** runs in this order: the last tick's events
(`Command.Finished` among them), the players' `net` events, timers due,
`time.Step`, the world components' `Tick`. Within each, the mods in the
load order: a mod after the mods it depends on, else the list's order.
While the game is paused only the inputs phase runs: `net` handlers and
forms work, `time.Step`, timers and the trains stand.

**Conflicts.** Within a phase the commands are applied by source: the
server's console, the dispatchers, the players' hands, then the mods. The
first applied wins: a later command on the same thing in the same tick is
refused as `"conflict"`, naming who changed it. So a person comes before a
mod, and an earlier mod before a later one. A mod's second command on the
same thing in one tick replaces its first. A dispatcher keeps mods off a
switch or a signal by locking it.

On the client a mod changes only what is its own: its windows, its view
objects, its lights and sounds. Writing the server's state there is an
error that says to ask the server through `net`.

## Reloading

A changed file reloads its whole mod on that side, between two ticks or
frames. If the new version fails to load, the old one keeps running.

1. Every file of the new version is compiled.
2. The old state is saved: `MOD.Save()` and every component's `Save()`.
3. The new version is loaded aside, then `MOD.Load(data)`.
4. The switch: the old version's `MOD.Unloading`; its handlers, timers,
   keys, documents, lights and sounds are cleared; the components take the
   new classes, keep their fields and get `Load(data)` and `Start`.
5. On a server the players get the new client parts and reload them too.

Hand over plain values in `Save`: the old version's functions stop working
at the switch. Watching files is on by default; it is switched off in the
"Scripts" window, the server's start form, `--no-mod-watch` or
`mod watch off`. `mod reload <id> fresh` reloads without `Save` and
`Load`.

## Errors

| Case | What happens |
|---|---|
| a Luau error in a call | the call stops; it is written once with the file, line and stack; the "Scripts" window counts it |
| a gone handle | a Luau error: "Light 7: the object is deleted" |
| a write on the client to the server's state | a Luau error: "Train.Name is the server's: ask the server through net" |
| an unknown field, a value of the wrong type or out of range | a Luau error that lists the known names or the range |
| no permission in `mod.json5` | a Luau error: "the mod has no permission 'track' (mod.json5)" |
| a call on the wrong side | a Luau error |
| no control right, a stale or conflicting command, the owner's rules, a limit | a refusal: `"rights"`, `"stale"`, `"conflict"`, `"rule"`, `"limit"`, with the reason |
| a call over its operations, a mod over its tick budget | the call stops, the mod is paused; the player or the admin resumes it |

An error in an event handler is written, and the next handler is called.
Limits: [limits](limits.md).

## The server's console

`mods` lists them (id, version, API, side, time a tick, memory, commands,
errors). `mod reload <id>`, `mod pause <id>`, `mod resume <id>`,
`mod settings <id>`, `mod set`, `mod watch on|off`. The server's window
has a «Моды» tab with the same.
