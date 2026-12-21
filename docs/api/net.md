# net

`local net = require("@openrts/net")`. Messages between a mod's server
and client parts. Both sides. **Built**: in single player the two sides
talk inside the program; over the network it needs the new server and
game (protocol v2, revision 3).

## `net.Event`

| Member | Signature | Side | What |
|---|---|---|---|
| `net.Event` | `(name: string, options: NetEventOptions?) -> NetEvent` | both | declares an event; declare it on both sides with the same options (in `shared/`) |
| `Name` | `string` | both | |
| `OnServer` | `Event<(Player, ...any)>` | server | a player's game sent it |
| `OnClient` | `Event<(...any)>` | client | the server sent it |
| `FireServer` | `(self, ...any) -> ()` | client | to the server, at once |
| `FireClient` | `(self, player: Player, ...any) -> ()` | server | to one player, phase 5 |
| `FireAll` | `(self, ...any) -> ()` | server | to everyone, phase 5 |
| `FireNear` | `(self, point: Vector, radius: number, ...any) -> ()` | server | to the players near a point, phase 5 |

`NetEventOptions`:

| Option | What | Default |
|---|---|---|
| `Unreliable` | "the latest wins": an older one still on its way is dropped | false |
| `MaxSize` | bytes packed, at most 64 KB | 16 KB |
| `MaxRate` | a second, from each player | 20 |

```luau
-- shared/events.luau
local net = require("@openrts/net")
return {
    Update = net.Event("update"),
    Request = net.Event("request", { MaxRate = 2 }),
}
```

## Rules

- Names are the mod's own: `"update"` in `station_stats` is
  `station_stats/update` on the wire, so mods do not clash.
- Reliable by default, in one ordered stream with the replicated fields:
  an event sent after a change arrives after it.
- **Values that cross:** nil, booleans, numbers, strings, Luau vectors,
  `Vector`s, `Location`s, handles (sent as their ids, found again on the
  other side, nil there when gone) and tables of those (keys strings or
  1..n; no cycles, no functions).
- The server checks each client event before the handler: its size, rate
  and values. The handler checks the rest: who sends it (`player.Role`, the
  crew rights), the types, the ranges. A client trusts nobody's shapes
  either.
- An event fired at a player who is gone is dropped. A mod sends at most
  64 KB a second to one player (all mods together); the rest waits, 4 MB at
  most.
