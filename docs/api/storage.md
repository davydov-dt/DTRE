# storage

`local storage = require("@openrts/storage")`. The mod's own data,
written at once. All **built**.

| Member | Type | Side | Where it is kept |
|---|---|---|---|
| `Save` | `KeyStore` | server | in the saved game (on a server: with every autosave and placement of the world) |
| `Server` | `FileStore` | server | text files in the server's folder of the mod; permission `files` |
| `Player` | `KeyStore` | client | the player's settings for this mod |

## `KeyStore`

| Member | Signature |
|---|---|
| `Get` | `(self, key: string) -> any` |
| `Set` | `(self, key: string, value: any) -> ()` |
| `Remove` | `(self, key: string) -> ()` |
| `Keys` | `(self) -> { string }` |

Values: nil, booleans, numbers, strings, Luau vectors, `Vector`s,
`Location`s and tables of those. No handles: keep their `Id`.

## `FileStore`

| Member | Signature |
|---|---|
| `Read` | `(self, name: string) -> string?` |
| `Write` | `(self, name: string, text: string) -> ()` |
| `Append` | `(self, name: string, text: string) -> ()` |
| `Remove` | `(self, name: string) -> ()` |
| `List` | `(self) -> { string }` |

File names: letters, digits, `_`, `-`, `.`; no folders, no `..`. Text only
(UTF-8). A wrong name is an error. This is how a server mod writes data for
an event's site.

## Limits

`storage.Server`: 16 MB a file, 256 MB a mod. `storage.Save`: 4 MB.
`storage.Player`: 1 MB. A write over them is refused with an error.

```luau
local count = storage.Save:Get("stops") or 0
storage.Save:Set("stops", count + 1)
storage.Server:Append("stops.csv", ("%d;%s\n"):format(time.Now(), train.Name))
```
