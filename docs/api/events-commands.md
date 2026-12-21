# Events, commands, timers

The common types every module uses. All **built**.

## Event

```luau
type Event<T...> = {
    Connect: (self, handler: (T...) -> ()) -> Connection,
    Once: (self, handler: (T...) -> ()) -> Connection,
}
```

| Member | What |
|---|---|
| `Connect(handler)` | calls `handler` every time the event fires |
| `Once(handler)` | calls it the next time only |

- Handlers are called in the order they connected: on the server in the
  mods' slot, on the client at the frame's start.
- An error in a handler is written, and the next handler is called; the
  connection stays.
- A connection belongs to the mod that made it and goes with it.

## Connection

| Member | What |
|---|---|
| `Connected` | `boolean`: still connected |
| `Disconnect()` | stops the calls |

## Command

A call that changes the simulation's state gives back a command instead
of changing it at once ([a mod's life](lifecycle.md#reading-and-changing-snapshot-and-commands)).

```luau
type CommandStatus = "queued" | "done" | "refused"
type Refusal = "rights" | "stale" | "conflict" | "rule" | "limit"
```

| Member | Type | What |
|---|---|---|
| `Status` | `CommandStatus` | `"queued"` until applied, then `"done"` or `"refused"` |
| `Refusal` | `Refusal?` | why it was refused, as a kind |
| `Reason` | `string?` | why, in the game's language (Russian first) |
| `Result` | `T?` | what it made: a train, a segment, an object, a component |
| `Finished` | `Event<(boolean, string?, Refusal?)>` | at the next mods' slot: ok, the reason, the refusal |

| Refusal | When |
|---|---|
| `"rights"` | the mod has no control right on that train's equipment, or a dispatcher locked the thing |
| `"stale"` | the thing changed since the snapshot the command was made from (a train coupled, say) |
| `"conflict"` | someone else changed the same thing this tick, or the mod's own later command replaced it |
| `"rule"` | the owner's rules: "the junction is held by the route of train 25" |
| `"limit"` | over a limit: 256 commands a tick, 64 segments, 10 000 objects |

Mistakes found at once (a wrong argument, no permission, the wrong side, a
gone handle) are Luau errors, not refusals. The command's table is read
only. On the client a mod's commands on its own view objects are `"done"`
at once.

```luau
local command = switch:Throw(1)
command.Finished:Once(function(ok, reason, refusal)
    if not ok then
        util.Log.Warn(("switch not thrown (%s): %s"):format(refusal or "?", reason or ""))
    end
end)
```

## Timer

What `util.After` and `util.Every` give.

| Member | What |
|---|---|
| `Active` | `boolean`: still waiting |
| `Cancel()` | stops it; its place among the mod's 4096 timers is freed |
