# input

`local input = require("@openrts/input")`. The client's. All **built**.

| Member | Signature | What |
|---|---|---|
| `Bind` | `(id: string, key: string, label: string, handler: () -> ()) -> Binding` | a key of the mod's own |
| `Unbind` | `(id: string) -> ()` | |
| `ObjectUnderCursor` | `() -> Object?` | the mods' world object nearest the mouse's ray (within 1.5 m, or 1.5 % of the distance); nil when none or the mouse is off the picture |
| `CarUnderCursor` | `() -> Car?` | the car under the mouse |

- `id`: `A-Z a-z 0-9 _ - .`, 64 characters at most; the mod's own, like
  `net`'s names.
- `key`: `"A"`, `"F5"`, `"Ctrl+Shift+I"`, `"Num5"`.
- `label`: what the key does, shown to the player (Russian first: use
  `tr`).
- 32 keys a mod (a server's mod: 16).

A `Binding`: `Id`, `Name` (the id it was bound by), `Key` (the key now,
the player's if he gave another), `Label`, `Unbind()`, `IsValid()`.

The mods' keys are listed in the "Scripts" window, «Клавиши модов», with
their labels; the player may change a key there. A key the game uses
itself stays the game's: the mod's does not fire, and the window marks the
conflict.

```luau
input.Bind("toggle", "Ctrl+Shift+I", tr("board.key"), function()
    if doc.Visible then doc:Hide() else doc:Show() end
end)
```
