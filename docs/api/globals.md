# Globals

Every mod's state has these names without `require`. All **built**.

| Global | Type | What |
|---|---|---|
| `SERVER` | `boolean` | true in the server's state |
| `CLIENT` | `boolean` | true in the client's state |
| `IsValid(value)` | `(any) -> boolean` | whether a handle still points at a living object, car, train, player… |
| `tr(key)` | `(string) -> string` | the mod's text in the player's language |
| `trf(key, …)` | `(string, ...any) -> string` | the same, `{1}`, `{2}`… filled |
| `print(…)` | | writes `util.Log.Info` |
| `require(path)` | | an engine module or a file ([a mod's files](mod-files.md#require)) |
| `MOD` | `ModInfo` | the mod itself, below |
| `Vector`, `Location` | | positions ([Vector and Location](vector-location.md)) |
| `component(name)` | `(string) -> ComponentClass` | a component class by name, from any module (for the types in the editor) |
| `COMPONENT` | `ComponentClass` | in a file of `components/` only: the class that file fills ([components](components.md)) |

Train plugins and display scripts have globals of their own:
[train plugins](train-plugins.md), [display scripts](display-scripts.md).

## `MOD`

Its type is `ModInfo`.

| Member | Type | What |
|---|---|---|
| `Id` | `string` | from `mod.json5` |
| `Name` | `string` | from `mod.json5` |
| `Version` | `string` | from `mod.json5` |
| `Api` | `string` | the API version it states, `"1.0"` |
| `Side` | `ModSide`: `"server"` or `"client"` | this state's side |
| `Settings` | `{ [string]: any }` | `mod.json5`'s settings as the admin or the player set them, PascalCase names |
| `SettingsChanged` | `Event<(string)>` | a setting changed; its name |
| `Unloading` | `Event<()>` | before the end or a reload's switch: write what is left |
| `Save` | `(() -> any)?` | set it to a function: the mod's state handed to the new version on a hot reload |
| `Load` | `((data: any) -> ())?` | set it to a function: takes that state in the new version |

```luau
local count = 0
MOD.Save = function(): any
    return { Count = count }
end
MOD.Load = function(data: any)
    if data then count = data.Count end
end
```

`Save` runs on the running version and `Load` on the new one, both before
the switch; an error in either keeps the old version running. Hand over
plain values only.

## `IsValid`

```luau
if IsValid(train) then
    print(train.Number)
end
```

A gone object's handle gives the error "the object is deleted" when used;
`IsValid` tells beforehand.
