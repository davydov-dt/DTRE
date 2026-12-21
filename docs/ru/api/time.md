# time

> Перевод [`docs/api/time.md`](../../api/time.md). Основной текст —
> английский: при расхождении верен он.

`local time = require("@openrts/time")`. Обе стороны; изменения — на
сервере. Всё **сделано**.

| Член | Сигнатура | Сторона | Что |
|---|---|---|---|
| `Now` | `() -> number` | обе | секунды игрового времени с начала сессии |
| `TimeOfDay` | `() -> number` | обе | секунды с полуночи |
| `Paused` | `boolean` | обе | игра на паузе |
| `Speed` | `number`, 1..3600 | обе | скорость часов |
| `Step` | `Event<(number)>` | сервер | каждый такт, его длина в игровых секундах |
| `Frame` | `Event<(number)>` | клиент | каждый нарисованный кадр, его длина в реальных секундах |
| `PauseChanged` | `Event<(boolean)>` | обе | пауза переключилась |
| `SetTimeOfDay` | `(seconds: number) -> Command<nil>` | сервер | задаёт время; фаза 1; разрешение `time` |
| `SetSpeed` | `(speed: number) -> Command<nil>` | сервер | задаёт скорость часов; фаза 1; разрешение `time` |
| `SetPaused` | `(paused: boolean) -> Command<nil>` | сервер | ставит на паузу или снимает; фаза 1; разрешение `time` |

- На клиенте `Now` и `TimeOfDay` — часы сервера, как их оценивает
  клиент.
- В одиночной игре пауза в меню или при загрузке — пауза и для модов.
  Изменение, которое делает игрок (пауза, часы на панели), побеждает
  команду мода в том же кадре.
- Команды делают то же, что `time`, `speed` и `pause` консоли сервера.

```luau
local time = require("@openrts/time")
time.Step:Connect(function(dt: number)
    if time.TimeOfDay() > 22 * 3600 and time.Speed == 1 then
        time.SetSpeed(10)
    end
end)
```

Целиком это делает пример `day_clock` ([примеры](examples.md)).
