# players

> Перевод [`docs/api/players.md`](../../api/players.md). Основной текст —
> английский: при расхождении верен он.

`local players = require("@openrts/players")`. Сервер видит всех
игроков, клиент — своего. Всё **сделано**. На сервере `Seat` и `Position`
игрока — nil.

## Модуль

| Член | Сигнатура | Сторона | Что |
|---|---|---|---|
| `All` | `() -> { Player }` | сервер | все в сессии |
| `Get` | `(id: PlayerId) -> Player?` | сервер | |
| `ByNick` | `(nick: string) -> Player?` | сервер | |
| `Local` | `Player?` | клиент | собственный игрок этой игры |
| `Joined` | `Event<(Player)>` | сервер | |
| `Left` | `Event<(Player)>` | сервер | |
| `RoleChanged` | `Event<(Player, Role)>` | сервер | игрок, его прежняя роль |

## Игрок

`Role` (роль в сессии): `"player"`, `"helper"`, `"dispatcher"`,
`"admin"`, `"observer"`. Роль в бригаде (`"driver"`, `"assistant"`) —
поездная ([trains](trains.md#владельцы-бригада-ведущий-права)).

| Член | Тип | Что |
|---|---|---|
| `Id` | `PlayerId` | номер в сессии |
| `Nick` | `string` | |
| `Role` | `Role` | |
| `Connected` | `boolean` | вышедший игрок сохраняет ручку, пока его не забудут |
| `Seat` | `Car?` | вагон, в котором он |
| `Position` | `Vector?` | где его камера |
| `OwnedTrains()` | `{ Train }` | |
| `CrewTrain()` | `(Train?, CrewRole?)` | поезд, на котором он работает, и его роль |
| `Message(text, kind?)` | `(boolean, string?)` | сервер, разрешение `players`: отправлено сразу, или почему нет |

`MessageKind`: `"box"` (окно сообщения), `"hint"` (подсказка), `"line"`
(строка сообщения, по умолчанию) — те же виды, что у сообщений поездного
плагина.

```luau
players.Joined:Connect(function(p)
    p:Message(trf("welcome", p.Nick), "box")
end)
```
