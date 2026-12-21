# players

`local players = require("@openrts/players")`. The server sees every
player; the client sees its own. All **built**. On the server a player's
`Seat` and `Position` are nil.

## The module

| Member | Signature | Side | What |
|---|---|---|---|
| `All` | `() -> { Player }` | server | everyone in the session |
| `Get` | `(id: PlayerId) -> Player?` | server | |
| `ByNick` | `(nick: string) -> Player?` | server | |
| `Local` | `Player?` | client | this game's own player |
| `Joined` | `Event<(Player)>` | server | |
| `Left` | `Event<(Player)>` | server | |
| `RoleChanged` | `Event<(Player, Role)>` | server | the player, his old role |

## A player

`Role` (the session's): `"player"`, `"helper"`, `"dispatcher"`, `"admin"`,
`"observer"`. A crew role (`"driver"`, `"assistant"`) is a train's
([trains](trains.md#owners-crew-authority-rights)).

| Member | Type | What |
|---|---|---|
| `Id` | `PlayerId` | the session's |
| `Nick` | `string` | |
| `Role` | `Role` | |
| `Connected` | `boolean` | a player who left keeps his handle until he is forgotten |
| `Seat` | `Car?` | the car he is in |
| `Position` | `Vector?` | where his camera is |
| `OwnedTrains()` | `{ Train }` | |
| `CrewTrain()` | `(Train?, CrewRole?)` | the train he works and his role in it |
| `Message(text, kind?)` | `(boolean, string?)` | server, permission `players`: sent at once, or why not |

`MessageKind`: `"box"` (a message box), `"hint"` (a hint), `"line"` (a
message line, the default): the kinds a train plugin's messages have too.

```luau
players.Joined:Connect(function(p)
    p:Message(trf("welcome", p.Nick), "box")
end)
```
