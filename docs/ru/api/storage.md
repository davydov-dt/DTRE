# storage

> Перевод [`docs/api/storage.md`](../../api/storage.md). Основной текст —
> английский: при расхождении верен он.

`local storage = require("@openrts/storage")`. Собственные данные мода,
пишутся сразу. Всё **сделано**.

| Член | Тип | Сторона | Где хранится |
|---|---|---|---|
| `Save` | `KeyStore` | сервер | в сохранении (на сервере — с каждым автосохранением и расстановкой мира) |
| `Server` | `FileStore` | сервер | текстовые файлы в папке мода на сервере; разрешение `files` |
| `Player` | `KeyStore` | клиент | настройки игрока для этого мода |

## `KeyStore`

| Член | Сигнатура |
|---|---|
| `Get` | `(self, key: string) -> any` |
| `Set` | `(self, key: string, value: any) -> ()` |
| `Remove` | `(self, key: string) -> ()` |
| `Keys` | `(self) -> { string }` |

Значения: nil, логические значения, числа, строки, `vector` Luau,
`Vector`, `Location` и таблицы из них. Ручек нет: храните их `Id`.

## `FileStore`

| Член | Сигнатура |
|---|---|
| `Read` | `(self, name: string) -> string?` |
| `Write` | `(self, name: string, text: string) -> ()` |
| `Append` | `(self, name: string, text: string) -> ()` |
| `Remove` | `(self, name: string) -> ()` |
| `List` | `(self) -> { string }` |

Имена файлов: буквы, цифры, `_`, `-`, `.`; без папок и `..`. Только текст
(UTF-8). Неверное имя — ошибка. Так мод сервера пишет данные для сайта
мероприятия.

## Пределы

`storage.Server`: 16 МБ на файл, 256 МБ на мод. `storage.Save`: 4 МБ.
`storage.Player`: 1 МБ. Запись сверх них отклоняется с ошибкой.

```luau
local count = storage.Save:Get("stops") or 0
storage.Save:Set("stops", count + 1)
storage.Server:Append("stops.csv", ("%d;%s\n"):format(time.Now(), train.Name))
```
