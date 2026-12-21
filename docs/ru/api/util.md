# util

> Перевод [`docs/api/util.md`](../../api/util.md). Основной текст —
> английский: при расхождении верен он.

`local util = require("@openrts/util")`. Обе стороны. Всё **сделано**.

| Член | Сигнатура | Что |
|---|---|---|
| `After` | `(seconds: number, handler: () -> ()) -> Timer` | вызывает `handler` один раз через столько секунд игрового времени |
| `Every` | `(seconds: number, handler: () -> ()) -> Timer` | вызывает его каждые столько секунд |
| `Log.Info`, `Log.Warn`, `Log.Error` | `(...any) -> ()` | строка журнала `mod <id>: <текст>` в `openrts.log` (на сервере — в журнале сервера) и в окне «Скрипты» |
| `Debug` | `(name: string, value: any) -> ()` | живое значение в окне «Скрипты» |
| `Json5.Encode` | `(value: any, options: { Json: boolean?, Indent: boolean? }?) -> string` | значение как текст JSON5 |
| `Json5.Decode` | `(text: string) -> any` | текст JSON5 (или JSON) как значение |
| `Units.KmhToMs`, `Units.MsToKmh` | `(number) -> number` | км/ч ↔ м/с |
| `Units.AtmToMPa`, `Units.MPaToAtm` | `(number) -> number` | атм (кгс/см²) ↔ МПа; 1 атм = 0,0980665 МПа |
| `ApiVersion` | `string` | версия API игры, `"1.0"` |

## Таймеры

- Они идут по игровому времени и стоят, пока игра на паузе: на сервере —
  в слоте модов, на клиенте — в кадре.
- `Every` никогда не срабатывает дважды за такт, чтобы догнать.
- Отрицательное время или NaN — ошибка.
- `Timer:Cancel()` останавливает таймер; `Timer.Active` говорит, ждёт ли
  он ещё ([Timer](events-commands.md#timer)).

```luau
local t = util.Every(60, function()
    util.Log.Info("игровая минута")
end)
-- позже
t:Cancel()
```

## JSON5

- `Encode` сортирует ключи; таблица с ключами 1..n — массив, пустая
  таблица — `[]`; `Vector` и `Location` — объекты из своих полей, `vector`
  Luau — массив. Цикл, функция или userdata — ошибка.
- `Json = true` пишет строгий JSON; `Indent = true` — отступ в два пробела.

## Журнал

Строки мода ограничены: 50 в секунду, 200 сразу. Сверх этого они не
пишутся, а одна строка сообщает, сколько пропущено. Окно «Скрипты» всё
равно хранит последние 64 строки мода.
