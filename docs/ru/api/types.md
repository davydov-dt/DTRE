# Типы и ручки

> Перевод [`docs/api/types.md`](../../api/types.md). Основной текст —
> английский: при расхождении верен он.

## Имена и единицы

- **PascalCase** в Luau для методов, полей и функций модулей
  (`obj:Get("Light").Range`, `world.Find`); **snake_case** в файлах
  (`mod.json5`, сцены): `half_angle` ↔ `HalfAngle`, сокращения — как слова
  (`Id`, `TcMax`).
- **Единицы:** метры, секунды, м/с, кг, Н, атм (кгс/см²), градусы.
  `util.Units` переводит км/ч и МПа.

## Идентификаторы

API никогда не показывает внутреннее устройство движка, указатели или
индексы массивов. Мод называет вещи только постоянными id и ручками.

| Что | Его id |
|---|---|
| объект мира | `ObjectId`: целое меньше 2^53 |
| вагон | `WagonId`: его постоянный номер, сохраняется при сцепках, расцепках и сохранениях |
| поезд | `TrainNumber`: его номер, никогда не повторяется, меньше 2^32 |
| игрок | `PlayerId`: номер в сессии |
| кусок пути | `TrackId`: непрозрачный, без арифметики, не индекс |
| стрелки, светофоры, маршруты станций, отрезки, платформы | непрозрачные числа, постоянные для одной сборки маршрута |
| оборудование | `EquipmentId`: строка, `"BrakeValve395"`, `"Controller"` или имя органа управления кабины из `.sd` |
| тип компонента | `"<id мода>/<Имя>"` или имя движка |

Списки, которые даёт API (`train:Cars()`), — новые массивы Luau в
заявленном порядке (от головы к хвосту); место в таком списке — не id.

## Ручки

Объект, компонент, вагон, поезд, светофор, игрок — это **ручки**
(userdata) по их id.

- Одна ручка на вещь в каждом состоянии: `==` и ключи таблиц работают.
- Ручка исчезнувшей вещи даёт ошибку «объект удалён»; `IsValid(h)` говорит
  это заранее.
- `h.X` ищется в таком порядке: методы, члены движка (`Id`, `Object`,
  `Transform`), объявленные поля, собственная таблица ручки
  (`GetTable()`). Переменная скрипта не закрывает ни метод, ни `Id`.
- Собственная таблица ручки — у каждого мода своя: переменные двух модов
  на одном объекте не встречаются.

## Что можно передавать

События `net` и `storage` принимают nil, логические значения, числа,
строки, `vector` Luau, `Vector`, `Location` и таблицы из них (ключи —
строки или 1..n; без циклов и функций). `net` принимает и ручки: они
отправляются как id и находятся заново на другой стороне, а там nil, если
исчезли. `storage` ручек не принимает: храните `Id`.

## Тексты

Тексты для игрока — сначала по-русски. `tr(key)` даёт текст мода на
языке игрока: `locale/<язык>.json5`, затем `locale/ru.json5`, иначе — сам
ключ; `trf(key, …)` подставляет `{1}`, `{2}`… Документ берёт то же как
`{{'key' | tr}}`. Строки журнала, которые пишет мод, идут как написаны;
собственные сообщения движка модам (ошибки, отказы) переводятся, как
каждая строка журнала.

## Версии

- Версия API — MAJOR.MINOR (`util.ApiVersion`, сейчас `"1.0"`). MINOR
  добавляет; MAJOR что-то убирает или меняет смысл.
- Мод указывает версию, для которой написан: `api: "1.0"` в `mod.json5`
  (`api: 1` значит `"1.0"`); `MOD.Api` возвращает её.
- Тот же MAJOR и MINOR игры тот же или новее — мод загружается. MINOR мода
  новее — не загружается, «обновите openRTS». MAJOR старее — загружается
  через слой совместимости, пока игра его держит (как минимум предыдущий
  MAJOR), иначе не загружается. MAJOR новее — не загружается.
- Член, который уйдёт, помечается устаревшим в MINOR и работает до
  следующего MAJOR; первое его использование модом пишет одну строку с
  заменой.
- Поля компонента: `COMPONENT.Version` и `Migrate`.

## Имена типов

Файл `sdk/mods/openrts.d.luau` называет эти типы; страницы описывают их
там, где они используются:

| Типы | Страница |
|---|---|
| `ModInfo`, `ModSide` | [глобальные имена](globals.md) |
| `Event`, `Connection`, `Command`, `CommandStatus`, `Refusal`, `Timer` | [события, команды, таймеры](events-commands.md) |
| `Vector`, `Location` | [Vector и Location](vector-location.md) |
| `UtilModule` | [util](util.md) |
| `TimeModule` | [time](time.md) |
| `WorldModule`, `RouteInfo`, `Season`, `WeatherKind`, `Weather`, `Object`, `TransformComponent`, `Visual`, `VisualNode`, `CarVisual`, `RayHit`, `CreateOptions` | [world](world.md) |
| `ComponentsModule`, `Component`, `ComponentClass`, `FieldSpec`, `Replication`, `FieldKind`, `FieldDescription`, `TypeDescription`, `ComponentLevel`, `EngineDoor`, `EngineDoors`, `EngineLights`, `EnginePantographs`, `EngineCargo` | [components](components.md) |
| `TrainsModule`, `Train`, `TrainKind`, `Car`, `CarKind`, `Load`, `TrackPlace`, `Crew`, `CrewMember`, `CrewRole`, `Authority`, `ControlRight`, `TrafficOptions`, `PlaceOptions` | [trains](trains.md) |
| `TrackModule`, `Switch`, `Signal`, `SignalMode`, `Platform`, `StationRoute`, `RouteChoice`, `Segment`, `SegmentState`, `SegmentOptions` | [track](track.md) |
| `PlayersModule`, `Player`, `Role`, `MessageKind` | [players](players.md) |
| `NetModule`, `NetEvent`, `NetEventOptions` | [net](net.md) |
| `StorageModule`, `KeyStore`, `FileStore` | [storage](storage.md) |
| `UiModule`, `Document`, `Element`, `UiEvent`, `OpenOptions`, `Form`, `ShowToOptions`, `Screen`, `ScreenOptions`, `Surface` | [ui](ui.md) |
| `RenderModule`, `LightOptions`, `LightHandle`, `Camera`, `Colour`, `PostEffectOptions`, `PostEffectHandle`, `TargetOptions`, `Target` | [render](render.md) |
| `SoundModule`, `SoundOptions`, `SoundHandle` | [sound](sound.md) |
| `InputModule`, `Binding` | [input](input.md) |
| `CabContext`, `CabDisplay`, `EngineContext`, `LocoContext`, `TrainWires`, `TrackAhead`, `TrackItem`, `PluginSound` | [поездные плагины](train-plugins.md) |
| `SurfaceLibrary`, `DisplayHandle` | [скрипты дисплеев](display-scripts.md) |
| `ObjectId`, `WagonId`, `TrainNumber`, `PlayerId`, `TrackId`, `EquipmentId` | эта страница |
