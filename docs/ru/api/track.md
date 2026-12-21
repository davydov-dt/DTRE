# track

> Перевод [`docs/api/track.md`](../../api/track.md). Основной текст —
> английский: при расхождении верен он.

`local track = require("@openrts/track")`. API централизации — работа
диспетчера (ДСП, ДНЦ) для любого поезда, и для поездов игроков тоже.
Читают обе стороны; команды — на сервере, разрешение `track`, применяются
в фазе 4. **Сделано**, кроме `LimitAt` и `Mileage` (*план*: пока ошибка).
В одиночной игре работает только `Switch:Throw`; остальные команды
получают отказ `"rule"`.

## Модуль

| Член | Сигнатура | Что |
|---|---|---|
| `Locate` | `(point: Vector) -> TrackPlace?` | место на пути, ближайшее к точке |
| `Switch` | `(id: number) -> Switch?` | |
| `Switches` | `() -> { Switch }` | |
| `SwitchesNear` | `(point: Vector, radius: number) -> { Switch }` | |
| `Signal` | `(idOrName: number \| string) -> Signal?` | по id или по литере |
| `Signals` | `(filter: string?) -> { Signal }` | |
| `Stations` | `() -> { string }` | |
| `Routes` | `(station: string, filter: string?) -> { StationRoute }` | маршруты станции |
| `Next` | `(train: Train, options: { Back: boolean? }?) -> { RouteChoice }` | маршруты, которые поезд может взять дальше |
| `QueueSegment` | `(train, route: StationRoute, options: SegmentOptions?) -> Command<Segment>` | ставит маршрут поезду в очередь (отрезок) |
| `Segments` | `() -> { Segment }` | все отрезки в очереди |
| `RouteTo` | `(train: Train, signals: { Signal \| string }) -> Command<nil>` | маршрут через эти светофоры |
| `CancelRoute` | `(train: Train) -> Command<nil>` | |
| `LimitAt` | `(place: TrackPlace) -> number` | м/с, 0 — неизвестно; *план* |
| `Mileage` | `(place: TrackPlace) -> (number, number)` | км и пикет; *план* |
| `Platforms` | `(station: string?) -> { Platform }` | |
| `PlatformAt` | `(place: TrackPlace) -> Platform?` | |
| `StationAt` | `(place: TrackPlace) -> string?` | |
| `SwitchChanged` | `Event<(Switch)>` | |
| `SignalChanged` | `Event<(Signal, string)>` | светофор, его прежнее показание |
| `SegmentChanged` | `Event<(Segment)>` | |

`SegmentOptions`: `Back?`, `Hold?`, `Rear?`, `Priority?`.

## Стрелка

`Id` (непрозрачный), `Branch`, `Branches`, `Locked` (замкнута диспетчером
от игроков и модов), `Held` (держится маршрутом), `Occupied`, `Position:
Vector`. `Throw(branch) -> Command<nil>`, `Lock(locked) -> Command<nil>`.
Отказ — пока она занята или держится маршрутом и пока диспетчер держит её
замкнутой; причина называется.

## Светофор

`Id` (непрозрачный), `Name` (литера в базе маршрута), `Aspect` (имя из
sigcfg: `"STOP"`, `"STOP_AND_PROCEED"`, `"RESTRICTING"`, `"APPROACH_1"`,
`"CLEAR_2"`…), `Mode` (тип `SignalMode`: `"manual"`, `"open"`, `"auto"`),
`Dispatcher` (показание выбрал диспетчер), `Position: Vector`, `Place:
TrackPlace`. Команды: `SetAspect(aspect)`, `Open()`, `Auto()`, `Close()`,
`Default()`, каждая `-> Command<nil>`. Их логика остаётся за скриптами
светофоров маршрута.

## Станции, маршруты, отрезки

- **Платформа** (`Platform`): `Id`, `Name`, `Station`, `Length`, `Place`.
- **Маршрут станции** (`StationRoute`): `Id`, `Name`, `Station`, `From`,
  `To`, `Flags`, `Laid`.
- **Выбор** из `Next` (`RouteChoice`): `Route`, `Back` (взят с конца),
  `Rear` (поезд идёт по нему хвостом вперёд), `MainTrack`, `WrongTrack`,
  `TrackLength?` (м, на путь станции), `Distance` (м до его начала).
- **Отрезок** (`Segment`): `Id`, `Train`, `Route`, `Back`, `Hold`, `Rear`,
  `Priority`, `State`, `Why?` (почему он ждёт — как показывают пульты),
  `Cancel() -> Command<nil>`. `State` (тип `SegmentState`): `"waiting"`,
  `"set"`, `"partial"` (задан на часть пути), `"occupied"` (поезд на нём),
  `"passed"`, `"cancelled"`.

Отрезки — очередь: централизация задаёт их по приоритету и очереди, мода —
как любого другого. Замыкание диспетчера или маршрут другого поезда
отказывают команде мода так же, как команде консоли.

```luau
-- Задать следующий маршрут каждому поезду ближе 2,5 км к станции.
local here = track.Signal("Н")
time.Step:Connect(function()
    for _, train in trains.Near(here.Position, 2500) do
        if #train:Segments() == 0 then
            local choices = track.Next(train)
            if choices[1] then
                track.QueueSegment(train, choices[1].Route)
            end
        end
    end
end)
```

Целиком это делает пример `station_auto`: с отказами и формой у
диспетчеров ([примеры](examples.md)).
