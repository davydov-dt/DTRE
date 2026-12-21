# Примеры

> Перевод [`docs/api/examples.md`](../../api/examples.md). Основной текст
> — английский: при расхождении верен он.

Целые моды с файлами в комментариях — в `sdk/mods/examples/` репозитория
openRTS. Скопируйте мод в `MODS_OPENRTS`, добавьте его в `[Mods]` файла
`openrts.ini` (или запустите сервер с `--mod <id>`) и меняйте. Большинство
из них запускают тесты (`openrts.mods`), так что они работают, как
написаны.

| Мод | Сторона | Что показывает |
|---|---|---|
| `day_clock` | сервер | часы ночью идут быстрее: `time.Step`, `time.SetSpeed` и его `Finished`, `MOD.Settings`, `MOD.SettingsChanged`, `require` файла `shared/clock.luau`, `trf` с `locale/ru.json5`; счётчик переживает горячую перезагрузку через `MOD.Save` и `MOD.Load` |
| `station_auto` | сервер | автоматика диспетчера для одной станции, для любого поезда: `track.Next`, `track.QueueSegment`, `Command.Finished` с отказом, `track.SegmentChanged`; форма у диспетчеров (`ui.ShowTo`, `client/ui/panel.rml`) |
| `station_stats` | сервер | статистика стоянок и грузов по станциям (`trains.Stopped`, `Started`, `CargoChanged`), отправляется игрокам через `net` (`shared/events.luau`), хранится в `storage.Save`, пишется для сайта мероприятия через `storage.Server` |
| `station_board` | клиент | окно с данными `station_stats`: `ui.Open`, модель данных, `input.Bind`, зависимость и `require("@station_stats/shared/events")`, `locale/ru.json5` |
| `barrier` | обе | шлагбаум — объект мира, который сервер ставит, где сказано в настройках (`world.Create` с `Model` и своим компонентом); его компонент `components/Barrier.luau` (`Fields`, `Relevance = "Near"`, `NetRate`, `Tick` на обеих сторонах, `FieldChanged`, `Save`/`Load`): сервер закрывает его, пока рядом поезд, а у каждого игрока стрела поворачивается через `Visual` или `Visual:Node` |
| `door_lamp` | обе | компонент вагона — лампа сигнализации дверей, которую правило подвижного состава ставит на пассажирские вагоны (уровень пака); его серверная часть читает `Doors` вагона, его `Lit` реплицируется; у игрока по бокам вагона мигают два `render.Light` |
| `simple_loco` | поездной плагин | учебный плагин в стиле `Cab` / `Engine` / `Loco`: ГВ, токоприёмник, контроллер, реверсор, поездной провод, игрушечный кран и компрессор, `OnSave`/`OnLoad`, `require` файла `helpers.luau`. Настоящей модели тяги и тормозов нет; ни один вагон игры его не называет |
| `sepia_pass` | клиент | собственный проход WGSL мода по картинке (`render.PostEffect("Shader")`, `client/shaders/sepia.wgsl`); его сила — настройка мода, передаётся в `Params`; рисуется, только пока у игрока включено «Шейдеры модов» |

`CargoChanged` в `station_stats` пока не срабатывает ([trains](trains.md)),
так что цифры грузов в нём пока пустые.
