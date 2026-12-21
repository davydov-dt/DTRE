# ui

> Перевод [`docs/api/ui.md`](../../api/ui.md). Основной текст —
> английский: при расхождении верен он.

`local ui = require("@openrts/ui")`. Окна, панели, надписи поверх
картинки, формы с сервера и экраны на вагонах — из документов **RmlUi**
(RML и RCSS, похожи на HTML и CSS). Клиент; формы — с сервера. Всё
**сделано**, кроме помеченного.

## Модуль

| Член | Сигнатура | Сторона | Что |
|---|---|---|---|
| `Open` | `(path: string, options: OpenOptions?) -> Document` | клиент | открывает документ мода; 16 на мод (мод сервера — 8) |
| `Message` | `(text: string, kind: MessageKind?) -> ()` | клиент | сообщение этому игроку: `"box"`, `"hint"` или `"line"` (по умолчанию); не больше 1024 байт |
| `ShowTo` | `(player: Player, path: string, model: table?, options: ShowToOptions?) -> (Form?, string?)` | сервер | открывает форму у игрока; разрешение `players`; nil и причина, если он не может её принять |
| `Screen` | `(car: Car, name: string, options: ScreenOptions) -> Screen` | клиент | документ, нарисованный на картинке вагона; 8 на мод |

`OpenOptions`: `Model?`, `Visible?`, `Kind?` (`"window"`, `"panel"` — без
заголовка, `"hud"` — поверх картинки, мышь не берёт), `Title?`, `Size?`
(`{ ширина, высота }` в пикселях).

`ShowToOptions`: `Title?`, `Closable?` (false — закрыть может только мод),
`Size?`.

`ScreenOptions`: `Surface` (картинка формы вагона или его кабины, поверх
которой рисовать: `"screen.ace"`), `Document`, `Size?` (по умолчанию
512 × 256), `Rate?` (не больше стольких перерисовок в секунду, 0..240; 0 —
каждый кадр), `Model?`.

## Документ

| Член | Что |
|---|---|
| `Id`, `Path` | |
| `Model` | таблица Luau, к которой привязан документ: `doc.Model.Speed = 72` перерисовывает только то, что её показывает |
| `Visible` | чтение и запись |
| `On(event, handler)` | `-> Connection`: обработчик щелчка по имени, которое вызывает разметка; `"Closed"` — игрок закрыл окно (скрыто, не удалено) |
| `GetElementById(id)` | `-> Element?` |
| `Show()`, `Hide()`, `Close()` | |
| `Draw(function(surface) … end)` | рисование кодом поверх документа, держится до новой отрисовки; `nil` — нет |
| `IsValid()` | |

`Element`: `ElementId` (его `id="…"`), `InnerRml` (чтение и запись),
`SetClass(name, on)`, `SetAttribute(name, value)` (никогда не `on…`),
`Focus()`.

`UiEvent` (что даёт щелчок): `Name`, `Value` (первый аргумент текстом),
`Number?` (то же числом), `Values` (поля документа — input, select,
textarea — по имени). В разметке: `data-event-click="name(value)"`.

```luau
local doc = ui.Open("ui/stats.rml", { Model = { Since = "", Stations = {} }, Visible = false })
doc:On("close", function(_e) doc:Hide() end)
```

## Форма

Документ, который сервер открывает у игрока (`ui.ShowTo`). Он лежит в
`client/` или `shared/` мода и пришёл со скачанным модом.

| Член | Что |
|---|---|
| `Id`, `Player`, `Path` | |
| `Model` | её изменения за такт уходят игроку одним сообщением |
| `OnEvent` | `Event<(string, { [string]: string }, string)>`: имя щелчка, поля формы, его значение |
| `Closed` | `Event<()>`: он её закрыл (формы больше нет) |
| `Close()`, `IsValid()` | |

Ушедший игрок её закрывает. У игрока открыто не больше 32 форм; документ
и модель — до 256 КБ каждый; ответ — до 64 полей по 4 КБ, 20 ответов в
секунду.

## Экран на вагоне

| Член | Что |
|---|---|
| `Id`, `Car`, `Name`, `Model` | |
| `On(event, handler)` | как у документа |
| `Draw(function(surface) … end)` | рисование поверх его документа |
| `Close()`, `IsValid()` | |

Рисуется у этого игрока поверх картинки вагона `Surface`, пока вагон
виден. *План:* экраны, объявленные поездным плагином на сервере, и
компонент мира `UiScreen`.

## Холст: `Surface`

Что получает функция `Draw`: пиксели картинки, (0, 0) — её левый верхний
угол; 1024 команды на рисунок. Его члены — простые функции:
`s.DrawRect(…)`, а не `s:DrawRect(…)`. Шрифт — семейство, загруженное для
документов (иначе Arial).

| Член | Что |
|---|---|
| `SetDrawColor(r, g, b, a?)` или `(colour)` | 0..255 каждое, или `Colour` |
| `SetTextColor(…)` | то же для текста |
| `Clear(…)` | вся картинка одним цветом |
| `DrawRect(x, y, w, h)`, `DrawOutlinedRect(x, y, w, h, thickness?)` | |
| `DrawLine(x0, y0, x1, y1, width?)` | |
| `DrawPoly(points)` | выпуклый, 3..64 точки `{ x, y, u?, v? }` |
| `DrawCircle(x, y, radius, thickness?)`, `DrawFilledCircle(x, y, radius)` | |
| `SetFont(family, size?, bold?, italic?)`, `SetTextPos(x, y)`, `DrawText(text, align?)` | align: 0 — влево, 1 — по центру, 2 — вправо |
| `SetMaterial(path)`, `NoTexture()` | картинка в папке `client/` мода |
| `DrawTexturedRect(x, y, w, h)`, `DrawTexturedRectUV(…, u0, v0, u1, v1)`, `DrawTexturedRectRotated(x, y, w, h, degrees)` | у повёрнутого x, y — центр |
| `SetScissor(x?, y?, w?, h?)` | без аргументов — снова везде |

`Colour` — это `"#rgb"`, `"#rrggbb"`, `"#rrggbbaa"` или `vector(r, g, b)`
от 0 до 1.

## Для всех документов

- Тема игры: `/openrts/theme.rcss`; шрифты с кириллицей.
- Тексты — через `tr` мода: `{{'key' | tr}}`.
- Мышь идёт сначала собственным окнам игры, потом документам, потом игре.
- Никакого кода в документах: атрибуты `on…` отклоняются.
- Картинки по ссылкам — *план*, под настройкой игрока «Картинки из сети»;
  сейчас они не читаются.
- Текст документа переносится у края окна или прокручивается и никогда не
  выходит за край.
