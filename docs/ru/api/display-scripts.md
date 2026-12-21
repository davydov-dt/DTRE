# Скрипты дисплеев

> Перевод [`docs/api/display-scripts.md`](../../api/display-scripts.md).
> Основной текст — английский: при расхождении верен он.

Дисплей кабины (экран современного локомотива) может рисовать скрипт на
Luau: `Script ( "x.luau" )` в описании дисплея. Эти скрипты **есть**
отдельно от модов и сохраняют свои глобальные имена. Как описываются
дисплеи — [Дисплеи поезда](../train-displays.md).

## Что задаёт скрипт

| Функция | Когда |
|---|---|
| `Draw(display)` | каждый раз, когда дисплей рисуется |
| `Event(display, name, value)` | щелчок по дисплею |

Не больше 20 мс на вызов.

## Таблица `display` (`DisplayHandle`)

| Член | Что |
|---|---|
| `Width`, `Height` | пиксели |
| `Name` | имя дисплея |
| `Car` | место его вагона в поезде, 1 — первый. Он старше правила «никаких индексов в API»: когда скрипты дисплеев войдут в API модов, это станет ручкой вагона |
| `Get(name)` | собственное значение дисплея, иначе встроенная переменная поезда (`display:Get("Speed")`, км/ч) |
| `Set(name, value)` | задаёт собственное значение дисплея (число, строку или логическое значение) |

## Глобальные имена

| Имя | Что |
|---|---|
| `surface` | холст (`SurfaceLibrary`): `SetDrawColor`, `SetTextColor`, `DrawRect`, `DrawOutlinedRect`, `DrawLine`, `DrawPoly`, `DrawCircle`, `DrawFilledCircle`, `SetFont`, `SetTextPos`, `GetTextPos`, `DrawText`, `GetTextSize`, `SetMaterial`, `NoTexture`, `DrawTexturedRect`, `DrawTexturedRectUV`, `DrawTexturedRectRotated`, `SetScissor` |
| `CurTime()` | секунды |
| `TEXT_ALIGN_LEFT`, `TEXT_ALIGN_CENTER`, `TEXT_ALIGN_RIGHT` | выравнивания для `DrawText` |

Холст тот же, что получают функции `Draw` модов
([ui](ui.md#холст-surface)), и ещё `GetTextPos` и `GetTextSize`. Цвет
здесь — таблица `{ r, g, b, a? }` (0..255) или четыре числа.

```luau
function Draw(display)
    surface.SetDrawColor(0, 0, 0)
    surface.DrawRect(0, 0, display.Width, display.Height)
    surface.SetFont("Consolas", 24, true)
    surface.SetTextColor(0, 255, 0)
    surface.SetTextPos(display.Width / 2, 10)
    surface.DrawText(string.format("%.0f км/ч", display:Get("Speed")), TEXT_ALIGN_CENTER)
end
```

Имена переменных, которые читает `Get`, перечислены в
[Дисплеях поезда](../train-displays.md).
