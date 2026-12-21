# components

> Перевод [`docs/api/components.md`](../../api/components.md). Основной
> текст — английский: при расхождении верен он.

`local components = require("@openrts/components")`. Обе стороны.
**Сделано**, кроме помеченного.

Компонент — часть данных и поведения на объекте мира или вагоне: движка
(`Transform`, `Model`, `Light`…) или собственный компонент мода на Luau.

## Модуль

| Член | Сигнатура | Сторона | Что |
|---|---|---|---|
| `Types` | `() -> { string }` | обе | все типы компонентов, которые знает сцена |
| `Describe` | `(typeName: string) -> TypeDescription?` | обе | поля, методы и события типа |
| `Emitted` | `Event<(Component, string, ...any)>` | сервер | слово от собственного компонента мода (`Emit`) |

`TypeDescription`: `Name`, `Label`, `Fields` (каждое — `FieldDescription`:
`Name`, `Kind`, `Label`, `Unit`, `Min?`, `Max?`, `Choices?`, `Replicated`,
`ReadOnly`, `Spawn` — задаётся только при создании, как модель вагона в
`CarData`), `Methods`, `Events`. `FieldKind`: `"boolean"`, `"integer"`,
`"real"`, `"text"`, `"vector"`, `"position"`, `"choice"`, `"object"`,
`"asset"`, `"list"`, `"structure"`.

## Ручка компонента

`obj:Get("Light")`, `car:Get("barrier/Barrier")`:

| Член | Что |
|---|---|
| `Object` | объект, на котором он стоит (у компонента вагона — вагон) |
| `Car` | вагон, для компонента на вагоне; nil у объекта мира |
| `Type` | `"Light"`, `"barrier/Barrier"` |
| `Enabled` | можно писать (на сервере — команда) |
| его поля | по именам в PascalCase, проверяются по описанию; запись на сервере — команды |
| `Set(fields)` | `-> Command<nil>`: несколько полей одной командой (сервер) |
| `FieldChanged` | `Event<(string, any)>`: имя поля и его старое значение |
| `GetTable()` | собственная таблица ручки, у каждого мода своя |
| `Emit(name, …)` | сервер, только мод его класса: слово коду мода (`components.Emitted`); 16 значений, 256 за такт |

Ручка ищет `h.X` в таком порядке: методы, члены движка (`Id`, `Object`,
`Transform`), объявленные поля, собственная таблица ручки.

## Компонент на Luau

Файл `components/` заполняет глобальное имя `COMPONENT`; его тип —
`<id мода>/<имя файла>`. Короткое имя работает, пока оно есть только у
одного мода.

```luau
-- components/Barrier.luau: тип "barrier/Barrier"
COMPONENT.Label = "Шлагбаум"
COMPONENT.Relevance = "Near"
COMPONENT.Radius = 1500
COMPONENT.NetRate = 2
COMPONENT.Fields = {
    Open = { Default = true, Label = "Открыт", Replicated = true },
    Reach = { Default = 300, Label = "Опускается, когда поезд ближе", Unit = "м", Min = 50, Max = 2000 },
}

function COMPONENT:Tick(dt: number)
    if SERVER then
        -- решить; запись self.Open — команда
    else
        -- двигать картинку через self.Object.Visual
    end
end
```

`ComponentClass`:

| Член | Что | Состояние |
|---|---|---|
| `Label` | имя в инспекторе, сначала по-русски | сделано |
| `Fields` | имя → `FieldSpec` | сделано |
| `Version` | версия полей | сделано |
| `Base` | имя родительского компонента: его поля и методы (`self.Base.Tick(self, dt)`) | сделано |
| `Relevance` | `"Always"`, `"Near"`, `"Owner"`, `"Crew"`: каким игрокам он приходит | сделано |
| `Radius` | метры для `"Near"`; 2000, если не задано | сделано |
| `NetRate` | не больше стольких изменений в секунду | сделано |

`FieldSpec`: `Default`, `Label?`, `Unit?`, `Min?`, `Max?`, `Choices?`,
`Asset?` (`"model"`, `"texture"`, `"sound"`, `"document"`), `Replicated?`,
`Kind?` (`"integer"`, `"object"`). `Replicated` (тип `Replication`):
`true`, `"Owner"`, `"Crew"`, `"Others"`, `"Initial"`; не задано — только
у сервера.

Обратные вызовы, которые может задать класс (`self` — компонент):

| Вызов | Когда | Состояние |
|---|---|---|
| `Start(self)` | после того как поля заданы | сделано |
| `Tick(self, dt)` | каждый шаг: на сервере в слоте модов (у вагона позже — в шаге его поезда), на клиенте каждый кадр | сделано |
| `FieldChanged(self, name, old)` | поле изменилось (на клиенте — и пришедшее) | сделано |
| `Destroy(self)` | перед уходом | сделано |
| `Save(self) -> any`, `Load(self, data)` | его собственные переменные при горячей перезагрузке | сделано; в сохранении — *план* |
| `Migrate(self, fields, from)` | поля более старой `Version` (файл сцены, перезагрузка на более новую `Version`), до их установки: `self` — класс, `fields` — таблица по именам полей, как было в файле (вектор — `{ x, y, z }`), `from` — версия, которая была; меняет `fields` или возвращает другую таблицу | **сделано** |

Имена движка (`Light`, `Transform`) занимать нельзя. Файл сцены хранит
компонент мода в snake_case: `{ type: "barrier/Barrier", open: false,
reach: 300 }`.

## Компоненты на вагонах

Вагон берёт компоненты, как объект: `car:Get`, `car:Has`,
`car:Components()` ([trains](trains.md)).

**Компоненты вагона от движка** — только для чтения: `car:Get("Doors")` и
остальные дают замороженную таблицу текущего мгновения; для более позднего
прочитайте снова.

| Имя | Тип | Члены |
|---|---|---|
| `Doors` | `EngineDoors` | `Open`, `Right`, `Left`, `GroupsOpen` (бит 1 — правая сторона, бит 2 — левая), `Doors` (каждая — `EngineDoor`: `Name`, `Group`, `Open` 0..1; только у игрока) |
| `Lights` | `EngineLights` | `Lit` (по номеру фонаря в `.eng`), `Shining` |
| `Pantographs` | `EnginePantographs` | `Wanted` (8), `Up` (8); только у электровоза |
| `Cargo` | `EngineCargo` | `Loadable`, `LoadMass`, `MassLimit`, `FillPercent`, `Loads`; только в одиночной игре |
| `Brakes` | | *план*: пока nil |

**Компоненты мода на вагоне** приходят с четырёх уровней; более поздний
уровень переопределяет более ранний:

| № | Уровень | Где | Состояние |
|---|---|---|---|
| 1 | пак | правило подвижного состава (`TRAINS/OPENRTS/STOCK/*.luau`): `c.components` | сделано |
| 2 | описание вагона | его `.eng` / `.wag`: `ORTSComponents ( Component ( "door_lamp/DoorLamp" Blink ( 2 ) ) SetComponent ( … ) RemoveComponent ( … ) )` | сделано |
| 3 | состав | правила состава | *план* |
| 4 | сам вагон | `car:AddComponent`, `car:RemoveComponent`, запись полей | сделано (в сохранениях пока не хранится) |

`car:ComponentLevel(typeName)` (сервер) говорит, какой уровень решил:
`"pack"`, `"definition"`, `"consist"`, `"instance"`. Мод собственного
класса пишет поля компонента вагона без разрешения `world`.
