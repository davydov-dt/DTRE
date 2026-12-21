# render

> Перевод [`docs/api/render.md`](../../api/render.md). Основной текст —
> английский: при расхождении верен он.

`local render = require("@openrts/render")`. Клиент. **Сделано**, кроме
камеры сцены в картинку мода (*план*) и шейдеров материалов (*план*, см.
[шейдеры](shaders.md)).

Ничего отсюда не передаётся по сети: игра каждого игрока рисует своё.

## Модуль

| Член | Сигнатура | Что |
|---|---|---|
| `Light` | `(at: Object \| Component \| Car \| Vector, options: LightOptions?) -> LightHandle` | точечный свет без теней; на объекте или вагоне едет вместе с ним и уходит вместе с объектом |
| `Line` | `(from: Vector, to: Vector, colour: Colour?, seconds: number?) -> ()` | отладочная линия на столько реальных секунд (0 — этот кадр) |
| `Text` | `(at: Vector, text: string, colour: Colour?, seconds: number?) -> ()` | отладочная надпись |
| `Camera` | `Camera` | `Position: Vector`, `Forward`, `Up` (`vector`), `Fov` (вертикальный, градусы); nil до первого кадра |
| `MaterialParam` | `(target: Object \| Component \| Car, name: "Colour" \| "Emission", value: (Colour \| number)?) -> ()` | цвета объекта или вагона у этого игрока |
| `PostEffect` | `(kind: "Grade" \| "Vignette" \| "Shader", options: PostEffectOptions?) -> PostEffectHandle` | цвет картинки после тональной кривой |
| `Target` | `(name: string, options: TargetOptions?) -> Target` | собственная картинка мода, нарисованная кодом и показанная поверх картинок моделей |

`Colour` — это `"#rgb"`, `"#rrggbb"`, `"#rrggbbaa"` или `vector(r, g, b)`
от 0 до 1.

## Свет

`LightOptions`: `Offset?` (местные метры; на вагоне x — вправо, y — вверх,
z — к его передней части), `Colour?` (белый), `Intensity?` (0..16, 1),
`Range?` (м, 0,1..200, 10), `Enabled?` (true), `Seconds?` (сам гаснет
через столько; nil — до `Destroy`).

`LightHandle`: `Enabled`, `Colour`, `Intensity`, `Range`, `Offset`,
`Destroy()`. 64 сразу на мод (мод сервера — 32).

```luau
local lamp = render.Light(car, { Offset = vector.create(1.6, 3.2, 0), Colour = "#ffaa00", Range = 8 })
util.Every(0.5, function() lamp.Enabled = not lamp.Enabled end)
```

## Отладочные линии и надписи

4096 за кадр на мод (мод сервера — 2048); остальные не рисуются.

## `MaterialParam`

- `"Colour"` умножает его картинку (0..16 каждое; число — серый).
- `"Emission"` добавляет свет (0..64 каждое, линейно).
- `nil` возвращает как было.
- Несколько модов на одном: цвета перемножаются, свечения складываются.
- 64 объекта и вагона сразу на мод (мод сервера — 32). Рисуют оба
  рендера.

## `PostEffect`

| Вид | Параметры |
|---|---|
| `"Grade"` | `Saturation` 0..2 (1), `Contrast` 0,5..2 (1), `Brightness` 0..4 (1), `Tint` 0..2 каждое (белый) |
| `"Vignette"` | `Strength` 0..1 (0,5), `Radius` 0,2..1,5 (0,8: где начинается затемнение), `Colour` (чёрный) |
| `"Shader"` | `Shader` (его файл `.wgsl`), `Params` (до 4): см. [шейдеры](shaders.md) |

Ручка (`PostEffectHandle`) читает и задаёт те же параметры, а ещё
`Enabled`, `Kind`, `Error` (у шейдера: почему он не рисуется; nil —
рисуется), `Destroy()`, `IsValid()`.

- Цветокоррекции перемножаются; показывается самая сильная виньетка. 4 на
  мод.
- `"Grade"` и `"Vignette"` бывают только у модов, которые игрок поставил
  сам (мод сервера получает ошибку), и только пока включена его настройка
  «Постэффекты модов: цвет и виньетка» (по умолчанию включена).
- Картинка должна идти через тональную кривую: рендер openRTS или
  включённый HDR.

## `Target`: картинки, нарисованные кодом

`TargetOptions`: `Size?` (`vector`, по умолчанию 512 × 512, не больше
2048 пикселей по каждой стороне), `Rate?` (не больше стольких
перерисовок в секунду, пока видна, 0..240; 0 — каждый кадр). 8 на мод (мод
сервера — 4).

| Член | Что |
|---|---|
| `Id`, `Name`, `Size` | |
| `Visible` | чтение и запись |
| `Draw(function(surface) … end)` | рисует её холстом ([ui](ui.md#холст-surface)); держится до новой отрисовки; nil — чёрная |
| `ShowOn(on, surface)` | показывает её поверх картинки `surface` (`"screen.ace"`) модели вагона и его кабины или объекта мира; 16 мест сразу |
| `Hide(on?, surface?)` | убирает с этой картинки; без картинки — со всех её мест; без аргументов — отовсюду |
| `Destroy()`, `IsValid()` | |

```luau
local board = render.Target("board", { Size = vector.create(512, 128), Rate = 2 })
board:Draw(function(s)
    s.Clear("#000000")
    s.SetTextColor("#ffcc00")
    s.SetFont("Arial", 48, true)
    s.SetTextPos(256, 40)
    s.DrawText("6001 Краснодар", 1)
end)
board:ShowOn(car, "screen.ace")
```

*План:* камера сцены в картинку мода (камера заднего вида, видеонаблюдение
станции): по выбору игрока, по умолчанию выключено, не больше 512 × 512 и
10 раз в секунду.
