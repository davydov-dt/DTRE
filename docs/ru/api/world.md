# world

> Перевод [`docs/api/world.md`](../../api/world.md). Основной текст —
> английский: при расхождении верен он.

`local world = require("@openrts/world")`. Обе стороны; изменения — на
сервере. **Сделано**: маршрут, земля, лучи (пока только по земле), погода
и время года; объекты мира.

## Модуль

| Член | Сигнатура | Сторона | Что |
|---|---|---|---|
| `Route` | `RouteInfo`: `{ Id, Name, Folder }` | обе | маршрут |
| `Find` | `(id: ObjectId) -> Object?` | обе | объект по id |
| `FindByName` | `(name: string) -> { Object }` | обе | объекты по имени |
| `WithTag` | `(tag: string) -> { Object }` | обе | объекты с меткой |
| `WithComponent` | `(typeName: string) -> { Object }` | обе | объекты с компонентом |
| `InRadius` | `(point: Vector, radius: number) -> { Object }` | обе | объекты возле точки |
| `Create` | `(name: string, options: CreateOptions?) -> Command<Object>` | обе | сервер: сетевой объект мира, фаза 1, разрешение `world`; клиент: объект только вида этого игрока, сразу |
| `ToLocation` | `(point: Vector) -> Location` | обе | метры → тайл и метры в нём |
| `FromLocation` | `(location: Location) -> Vector` | обе | и обратно |
| `ToLatLon` | `(point: Vector) -> (number, number)` | обе | широта и долгота |
| `GroundHeight` | `(point: Vector) -> number?` | обе | высота земли там; nil вне земли |
| `Raycast` | `(from: Vector, direction: vector \| Vector, length: number) -> RayHit?` | обе | первое попадание луча, до 10 км; пока только по земле (`Object` и `Car` — nil) |
| `Weather` | `Weather`: `{ Kind, Dynamic }` | обе | `Kind`: `"clear"`, `"rain"`, `"snow"`, `"storm"` |
| `Season` | `Season` | обе | `"spring"`, `"summer"`, `"autumn"`, `"winter"` |
| `WeatherChanged` | `Event<(Weather)>` | обе | погода изменилась |
| `SetWeather` | `(kind: WeatherKind, options: { Dynamic: boolean?, Seed: number? }?) -> Command<nil>` | сервер | фаза 1, разрешение `world` |
| `SetSeason` | `(season: Season) -> Command<nil>` | сервер | фаза 1, разрешение `world` |

`CreateOptions`: `Parent: Object?`, `Position: Vector?`, `Rotation:
vector?` (градусы), `Tags: { string }?`, `Components` (тип → его поля).

`RayHit`: `Position: Vector`, `Normal: vector`, `Distance`, `Object?`,
`Car?`, `Terrain: boolean`.

```luau
local cmd = world.Create("Шлагбаум", {
    Position = Vector.new(1000, 0, 2000),
    Rotation = vector.create(0, 90, 0),
    Components = {
        Model = { File = "barrier/arm.s" },
        ["barrier/Barrier"] = { Reach = 300 },
    },
})
cmd.Finished:Once(function(ok)
    if ok then print("поставлен", cmd.Result.Id) end
end)
```

## Объект

Ручка объекта мира. На сервере его изменения — команды, применяемые в
фазе 1, а чтение даёт снимок; на клиенте меняются только объекты
собственного вида игрока, сразу.

| Член | Сигнатура | Что |
|---|---|---|
| `Id` | `ObjectId` | целое меньше 2^53, постоянное |
| `Name` | `string` | запись на сервере — команда |
| `Active` | `boolean` | запись на сервере — команда |
| `Parent` | `Object?` | |
| `Children` | `(self) -> { Object }` | |
| `Transform` | `TransformComponent` | `Position: Vector`, `Rotation: vector` (градусы), `Scale: vector` |
| `Get`, `Has` | `(self, typeName) -> Component?`, `-> boolean` | компонент ([components](components.md)) |
| `Add` | `(self, typeName, fields?) -> Command<Component>` | добавляет компонент |
| `Remove` | `(self, typeName) -> Command<nil>` | убирает его |
| `Destroy` | `(self) -> Command<nil>` | убирает объект |
| `AddTag`, `RemoveTag` | `(self, tag) -> Command<nil>` | метка — от 1 до 64 байт |
| `HasTag`, `Tags` | `(self, tag) -> boolean`, `(self) -> { string }` | |
| `Changed` | `Event<(string)>` | компонент изменился; его тип |
| `Destroying` | `Event<()>` | объект уходит |
| `GetTable` | `(self) -> table` | собственная таблица мода на нём, пишется сразу; таблицы двух модов не встречаются |
| `Visual` | `Visual` (клиент) | как он выглядит у этого игрока, ниже |

На клиенте запись в поле объекта мира — ошибка «<Тип>.<Поле> — состояние
сервера: попросите сервер через `net`».

## `Visual`: как он выглядит у этого игрока

Не передаётся и не сохраняется: игра каждого игрока двигает свою
картинку.

| Член | Что |
|---|---|
| `Offset` | `vector`, местные метры |
| `Rotation` | `vector`, градусы вокруг x, y, z |
| `Scale` | `vector` |
| `Visible` | `boolean` |
| `Node(name)` | узел его модели, `VisualNode` |

`VisualNode` ставит один узел нарисованной модели, в собственных осях
узла:

| Член | Что |
|---|---|
| `Name` | как спросили (регистр любой); имя, которого в форме нет, ничего не ставит |
| `Visible` | false: его собственные части скрыты, дочерние видны |
| `Offset` | `vector`, метры, в пределах 1000 |
| `Rotation` | `vector`, градусы |
| `Scale` | `vector`, от 0 до 100 каждое |
| `Animation` | `number?`: 0..1 собственной анимации узла в форме; nil — покой |
| `Reset()` | обратно к собственной позе формы |

Не больше 1024 узлов сразу на мод (мод сервера у игрока — 512). У `Visual`
вагона есть только `Node` ([trains](trains.md)): сам вагон рисуется там,
где его ставит игра.

## Компоненты движка у объектов

`Transform` (`Position`, `Rotation`, `Scale`), `Model` (`File`), `Light`
(`Colour`, `Intensity`, `Range`, `HalfAngle`, `Kind`), `MstsLink`
(`TileX`, `TileZ`, `Uid`) и компоненты, которые делает конвертер
маршрутов. `components.Types()` перечисляет их все, `components.Describe`
называет их поля.
