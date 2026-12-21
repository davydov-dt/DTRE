# trains

> Перевод [`docs/api/trains.md`](../../api/trains.md). Основной текст —
> английский: при расхождении верен он.

`local trains = require("@openrts/trains")`. Обе стороны; команды — на
сервере. **Сделано**, кроме `Place` (*план*); `CargoChanged` пока не
срабатывает, а `Car:Loads()` пуст.

## Модуль

| Член | Сигнатура | Сторона | Что |
|---|---|---|---|
| `All` | `() -> { Train }` | обе | все поезда |
| `Get` | `(number: TrainNumber) -> Train?` | обе | по номеру |
| `Near` | `(point: Vector, radius: number) -> { Train }` | обе | поезда возле точки |
| `Car` | `(id: WagonId) -> Car?` | обе | вагон по его постоянному id |
| `Couple` | `(first: Train, second: Train) -> Command<Train>` | сервер | фаза 3, разрешение `trains` |
| `Place` | `(consist: string, at: TrackPlace, options: PlaceOptions?) -> Command<Train>` | сервер | *план*; `PlaceOptions`: `Number?`, `Name?`, `Forward?` |
| `Added`, `Removed` | `Event<(Train)>` | обе | |
| `Spawning` | `Event<(TrainDraft)>` | сервер | поезд до постройки ([ниже](#до-постройки-поезда)) |
| `Coupled` | `Event<(Train, { Car })>` | обе | поезд теперь, принятые вагоны |
| `Parted` | `Event<(Train, Train)>` | обе | поезд, ушедшая от него часть |
| `Stopped`, `Started` | `Event<(Train)>` | обе | его скорость упала ниже или поднялась выше 0,1 м/с |
| `KindChanged` | `Event<(Train, TrainKind)>` | обе | поезд, его прежний вид |
| `CrewChanged` | `Event<(Train)>` | обе | его владельцы, бригада или права управления |
| `CargoChanged` | `Event<(Car, { Load }, { Load }, Player?)>` | сервер | до, после, кто; *план*: пока не срабатывает |

В одиночной игре клиент видит поезда сцены.

## Поезд

`TrainKind`: `"player"`, `"static"`, `"traffic"`, `"loose"`.

| Член | Тип | Что |
|---|---|---|
| `Number` | `TrainNumber` | его id, никогда не повторяется |
| `Name`, `Notes` | `string` | как их дал диспетчер |
| `Kind` | `TrainKind` | |
| `Speed`, `Length`, `Mass`, `Moving` | м/с, м, кг, `boolean` | |
| `Version` | `number` | версия его устройства: вагоны, владельцы, бригада; команда, сделанная до изменения, устарела |
| `Head`, `Rear` | `TrackPlace?` | nil, пока его нет на пути |
| `Cars()` | `{ Car }` | от головы к хвосту; новый список |
| `GetOwners()` | `{ Player }` | |
| `GetCrew()` | `Crew` | ниже |
| `GetAuthority()` | `Authority` | кто его считает: `{ Kind = "server" }` или `{ Kind = "host", Player }` |
| `CanControl(who, equipment)` | `boolean` | может ли игрок или мод (`MOD`) работать этим оборудованием |
| `GetControlPermissions()` | `{ [EquipmentId]: ControlRight }` | каждое `ControlRight`: `Roles`, `Players`, `Mods` |
| `Platform()` | `Platform?` | платформа, у которой он стоит |
| `Segments()` | `{ Segment }` | очередь его маршрута ([track](track.md)) |

**Команды** (сервер; разрешение `trains` и права управления поездом для
мода; поезд без владельца и бригады даёт их модам):

| Член | Сигнатура | Фаза |
|---|---|---|
| `Hand` | `(self, control: string, state: number) -> Command<nil>` | 1 |
| `Go`, `Stop`, `Turn` | `(self) -> Command<nil>` | 1 |
| `SetTraffic` | `(self, options: TrafficOptions) -> Command<nil>` | 1 |
| `Cut` | `(self, before: Car) -> Command<Train>`: этот вагон и те, что за ним, уходят | 3 |
| `SetKind` | `(self, kind: TrainKind) -> Command<nil>` (не `"player"`) | 1 |
| `SetName`, `SetNotes` | `(self, text: string) -> Command<nil>` | 1 |
| `Remove` | `(self) -> Command<nil>` | 3 |

`TrafficOptions`: `TopSpeed?` (м/с, 0 — своя), `Up?`, `Down?` (м/с²),
`Couple?`. Они делают то же, что `hand`, `traffic`, `cut`, `kind`, `name`,
`notes` и `remove` консоли сервера. Нет разрешения — ошибка Luau; нет прав
— отказ `"rights"`.

## Владельцы, бригада, ведущий, права

Это четыре отдельные вещи:

- **владельцы** — игроки, которым поезд принадлежит (`GetOwners`);
- **бригада** — кто работает на нём сейчас: машинист и помощник
  (`GetCrew`);
- **ведущий** — кто его считает: сервер или игра игрока (`GetAuthority`);
- **права управления** — кто может работать каждой частью его
  оборудования (`CanControl`, `GetControlPermissions`). `EquipmentId` —
  строка: `"BrakeValve395"`, `"Controller"` или имя органа управления
  кабины из `.sd`.

`Crew`: `GetMembers() -> { CrewMember }`, `GetDriver() -> CrewMember?` (за
пультом ведущей кабины), `GetAssistant() -> CrewMember?`. `CrewMember`:
`GetRole()` (`"driver"` или `"assistant"`, тип `CrewRole`),
`GetPlayer()`, `GetCab()` (вагон, в котором он работает).

## Вагон

`CarKind`: `"engine"`, `"passenger"`, `"freight"`, `"tender"`, `"other"`.

| Член | Тип | Что |
|---|---|---|
| `Id` | `WagonId` | его постоянный номер, сохраняется при сцепках, расцепках и сохранениях |
| `Train` | `Train` | |
| `Flipped` | `boolean` | |
| `File` | `string` | его `.eng` / `.wag` |
| `Name`, `Kind`, `Mass`, `Speed` | | `Mass` на сервере пока 0 |
| `Place` | `TrackPlace?` | на сервере пока только его `Position` |
| `Visual` | `CarVisual` (клиент) | только `Node(name)` ([world](world.md#visual-как-он-выглядит-у-этого-игрока)) |
| `Get`, `Has`, `Components` | | его компоненты ([components](components.md#компоненты-на-вагонах)) |
| `AddComponent`, `RemoveComponent` | `-> Command<Component>`, `-> Command<nil>` | сервер, фаза 1: уровень самого вагона |
| `ComponentLevel` | `(self, typeName) -> ComponentLevel?` | сервер; nil у игрока |
| `GetData` | `(self, path: string) -> any` | значение из данных вагона, как оно у него сейчас ([ниже](#данные-вагона)) |
| `SetData` | `(self, path: string, value) -> Command<nil>` | сервер, фаза 1: значение только для этого вагона |
| `ResetData` | `(self, path: string?) -> Command<nil>` | сервер, фаза 1: снова значение из файла; без пути — все |
| `Loads` | `() -> { Load }` | `Load = { Cargo, Mass }`; пустой список, пока груз вагонов не дошёл до модов |

`TrackPlace`: `Track` (непрозрачный `TrackId`; 0 — неизвестно), `Offset`
(метры вдоль него), `Forward`, `Position: Vector?`.

### Данные вагона

То, что `.eng` / `.wag` вагона задаёт всем вагонам этого файла — массу,
тормозные силы, сцепки, мощность локомотива, — можно читать и ставить
одному вагону из Luau. Поля описаны один раз, типами `CarData` и
`EngineData`: `components.Describe("CarData")` перечисляет их с единицами
и пределами. Путь — имена полей через точку; элемент списка — по номеру
с 1; поля самого локомотива начинаются с `Engine.`:

```luau
local force = car:GetData("Brakes.MaxBrakeForce")   -- Н
car:SetData("Brakes.MaxBrakeForce", force * 0.85)   -- только этому вагону
car:SetData("Couplings.2.BreakTension", 3e6)        -- его задняя сцепка
car:SetData("Engine.MaxPower", 2.4e6)               -- у локомотива
car:ResetData("Brakes.MaxBrakeForce")               -- снова как в файле
```

- `GetData` даёт значение, которое у вагона сейчас: своё, если оно
  поставлено, иначе из файла. Работает на обеих сторонах; игра игрока
  читает то, что поставил сервер. Имя, которого нет, или поле, которое
  движок оставляет себе, — ошибка.
- `SetData` — команда серверной стороны, выполняется в фазе 1. Нужно
  разрешение `cardata` (отдельное: `trains` его не даёт, а оно не даёт
  управления поездами). Вагон получает собственную копию данных файла;
  файл и остальные вагоны этого файла не меняются. Физика сервера читает
  значение со следующего шага поезда. Сохранённая расстановка хранит его
  вместе с вагоном.
- Каждое значение проверяется, и ошибка говорит, что не так: тип; число
  должно быть конечным и в пределах поля (`Describe` даёт `Min` и `Max`;
  массы, силы, давления не бывают отрицательными); элемент списка должен
  быть (`Couplings.3` у двух сцепок — ошибка).
- Поля с пометкой `Spawn` в описании (модель, длина, оси, тип тормозного
  оборудования, огни, звуки) задаются только при создании вагона: на
  существующем вагоне `SetData` даёт на них ошибку; ставьте их в
  `trains.Spawning`. Ставится одно значение за раз, не список и не
  структура целиком.
- Когда поезд появился (`trains.Added`), он уже построен: ставьте то, что
  меняется на лету; для поезда, который ставит игрок или диспетчер,
  событие приходит до первого шага поезда. Пример:
  `sdk/mods/examples/car_tuning`.
- Игры игроков получают значения (и какой мод поставил каждое) вместе с
  вагоном, в том числе игрок, подключившийся позже, и ставят их своей
  копии поезда. Инспектор вагона (F5, правый щелчок по вагону) показывает
  каждое изменённое поле: значение в файле, действующее значение, мод.
- Локомотив под старой DLL считает тягу и свои приборы по собственным
  файлам: значения `Engine.`, поставленные здесь, до DLL не доходят. Масса
  вагона и значения вагонов доходят: их считает сервер.

### До постройки поезда

`trains.Spawning` (сервер) срабатывает до постройки поезда: обработчик
получает его заготовку и меняет данные вагонов, в том числе поля с
пометкой `Spawn`. Команд здесь нет: значения пишутся сразу, а поезд
строится из того, что осталось после обработчиков всех модов.

Событие срабатывает одинаково на сервере и в одиночной игре: оба готовят
поезд одним и тем же кодом, так что мод ведёт себя одинаково. В одиночной
игре оно срабатывает и для стартового поезда, до первого кадра игры; мод
подключает обработчик в своём главном файле, как ниже.

```luau
trains.Spawning:Connect(function(draft: TrainDraft)
    for _, car in draft.Cars do
        if car.File:find("gondola") then
            car:SetData("Length", car:GetData("Length") + 0.4)  -- поле Spawn
            car:SetData("Mass", 23500)
        end
    end
end)
```

| `TrainDraft` | Тип | Что |
|---|---|---|
| `Number` | `TrainNumber` | номер, который получит поезд |
| `Name` | `string` | его имя, может быть пустым |
| `Kind` | `TrainKind` | `"player"`, `"static"`, `"traffic"`, `"loose"` |
| `Cars` | `{ CarDraft }` | от головы к хвосту |

| `CarDraft` | Сигнатура | Что |
|---|---|---|
| `Index` | `number` | место в поезде, с 1 |
| `Id` | `WagonId` | id, который получит построенный вагон (`trains.Car(id)` после `trains.Added`) |
| `File` | `string` | его `.wag` / `.eng`, `"folder\name.wag"` |
| `Flipped` | `boolean` | |
| `GetData` | `(self, path: string) -> any` | значение, как оно стоит в заготовке |
| `SetData` | `(self, path: string, value)` | пишется сразу; нужно `cardata`; если значение не подходит — ошибка с причиной |
| `ResetData` | `(self, path: string?) -> boolean` | снова значение файла; false: ничего не было поставлено |

- Моды вызываются в порядке загрузки; каждый видит то, что поставили
  предыдущие.
- Недопустимое значение даёт ошибку при записи (оберните в `pcall`, чтобы
  продолжить); поезд строится без него.
- После обработчиков сервер строит поезд. Если с изменениями он не
  строится (слишком длинный для своего места, упирается в другой поезд),
  он строится заново без изменений модов, и журнал об этом говорит.
- Заготовка живёт только внутри события: `CarDraft`, сохранённый на
  потом, даёт ошибку. Дальше пользуйтесь `trains.Added` и
  `trains.Car(id)`.
- Значения остаются на построенных вагонах, как поставленные через
  `car:SetData`: игроки их получают, сохранённая расстановка их хранит.

```luau
for _, train in trains.All() do
    if train.Kind == "traffic" and not train.Moving then
        train:Go()
    end
end
```
