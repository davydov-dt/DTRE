# Своя сигнализация: план реализации

> Перевод [`docs/native-signalling-implementation.md`](../native-signalling-implementation.md).
> Основной текст — английский: при расхождении верен он.

Статус: план (2026-12-13); этап 1а и части 1 и 2 этапа 1 построены 2026-12-18
(их состояние — в этапах). Он превращает `native-signalling.md`
(что и зачем) в модули, файлы, интерфейсы, данные и этапы с их
критериями готовности. Его исходные данные: код как он есть (обследован
2026-12-13, «Что есть в коде» ниже) и исследования 2026-12-13 (настоящая
централизация СНГ, другие симуляторы, ассеты RTS, схемы станций,
национальные системы, японская диспетчеризация), сведённые вместе с их
противоречиями и 63 рекомендациями вне репозитория. Где исследования
поправили первый план, этот план следует поправке и говорит об этом
(`native-signalling.md` поправлен вместе с ним). Картинки каждого экрана —
в `images/signalling/` («Сторона пользователя»).

Значения, помеченные **(по умолчанию)**, действуют, пока пользователь не
решит иначе; что не решено, перечислено в конце. Замечания пользователя от
2026-12-13 (постоянные номера поездов, экземпляры маршрутов, порядок тика,
безопасные отказы, расширяемые показания, токены подтверждения, нумерация
репликации, никаких циклов зависимостей) учтены; они уточняют архитектуру и
не добавляют первой версии ни одной функции.

## Термины

Слова, которыми пользуются код, интерфейс и `tr()`, у каждого одно значение:

- **Секция** (section): секция контроля занятости, ограниченная изостыками;
  занята или свободна целиком. Виды: путевая, стрелочная, блок-участок.
  Глухое пересечение — не отдельный вид: участки двух его путей исключают
  друг друга (**пересечение**, «Состояние (2026-12-20): глухие
  пересечения»).
- **Изостык** (joint): граница секции: у светофора (не у логических голов),
  у предельного столбика стрелки (её габарит на каждой ветке), на границе
  перегона или поставленный автором.
- **Маршрут** (route): от начального светофора до конца, его секции по
  порядку, его стрелки с положениями, его охранные стрелки, его участок
  приближения.
- **Участок приближения** (approach): секции перед начальным светофором,
  при занятости которых отмена идёт с выдержкой; по правилам СНГ — по виду
  светофора: у входного это один блок-участок при АБ-3 и два при АБ-4
  (исследование А §2.4). Одно определение для замыкания по приближению,
  звонка и правил.
- **Предварительное / полное замыкание** (preliminary / full locking): как
  замыкается маршрут — по тому, свободен или занят его участок приближения
  в момент замыкания.
- **Автодействие** (auto working): заданный маршрут остаётся заданным и
  снова открывается после каждого поезда; ручная отмена его прекращает.
  Свойство централизации. *Поправка:* первый план называл этим словом
  «маршрут, который запрашивает себя сам, когда занят его участок
  приближения»; это автоустановка маршрутов.
- **Национальный профиль** (national profile): весь набор страны:
  показания и правила, функции централизации, роли и режимы станций, пульт
  и вид автоматики. Один на маршрут; см. «Национальные профили» ниже.
- **Автоустановка маршрутов** (automatic route setting, PRC): клиент API
  команд, который запрашивает маршруты по плану или по подходящим поездам.
  Никогда не часть централизации. Её вид и значение по умолчанию задают
  профиль и настройка сервера «Автоматика маршрутов».
- **АВТО / РУЧН** (AUTO / MANUAL): работает ли автоустановка маршрутов на
  районе управления (или горловине) в одном направлении. Только в японском
  профиле.
- **Район управления** (district): объекты, которыми командует один
  распорядитель. **Парк** (park): группа путей станции для просмотра.
  *Поправка:* первый план их смешивал; ДСП открывает парк, чтобы его
  видеть, а командует своим районом.
- **Ответственная команда** (responsible command): опасная команда
  (искусственное размыкание, вспомогательный перевод стрелки,
  пригласительный, вспомогательная смена направления, открытие закрытого
  пути): подтверждается дважды, с причиной, считается, пишется в журнал.
- **Пригласительный** (invitation): как маршрут (пригласительный маршрут)
  или как команда на светофор; горит, только пока ДСП его держит (в МПЦ:
  маршрут подготовлен, директива подана, затем ПКМ — правая кнопка мыши —
  удерживается до проследования светофора головой поезда; движенец из
  тестеров, 2026-12-13), без таймера.
- **Вариантный маршрут** (variant route): выбирается вариантной кнопкой
  «В<n>» — точкой на схеме без светофора и изостыка, на куске пути, по
  которому идёт только другой путь; набирается так: начало, вариантная
  кнопка (если надо — несколько по порядку), конец (движенец из тестеров,
  2026-12-14, фото пульта МПЦ: «В4 — это кнопка вариантного маршрута»,
  «начало — вариант — вариант (если надо несколько) — конец»).
  **Составной маршрут** (compound route): цепочка маршрутов, задаваемая как
  один.
- **План поезда** (train plan): остановки, пути, времена, порядок и
  удержания; рисуется линией поезда на графике движения.

## Что есть в коде (2026-12-13)

Коротко, с местами, которые план меняет. Номера строк — на 2026-12-13.

- **Топология.** `formats/track_database.hpp` (узлы и элементы TDB),
  `simulation/track_network.hpp` (`TrackNetwork`, `JunctionState` с
  `selected`, `occupied`, `reservations`, `clearance`; `throw_junction`
  мгновенный; `take_wanted_switches`), `simulation/track_traveller.hpp`
  (`TrackTraveller::leave` пишет состояние стрелки из шага поезда).
  Идентификаторы: стрелочный или векторный узел — индекс его узла TDB,
  элементы — их TrItemId. **У секции идентификатора нет нигде.**
- **Занятость.** Скрыта внутри `SignalSystem::Impl` (`signals.cpp`,
  пересобирается из протяжённости каждого поезда в `update`), продублирована
  в `GameServer::Impl::extent`.
- **Светофоры RTS.** `simulation/signals.hpp` (`SignalSystem`: ВМ sigscr,
  головы, юниты сервера из `.rtsdb`, удержания, переопределения; `update` с
  шагом 0,05 с).
- **Централизация сегодня** живёт внутри `server/src/game_server.cpp`
  (8 460 строк): `HeldRoute`, словарь `routes` по id поезда (маршруты без
  поезда — со сдвигом id), множество замкнутых стрелок `locked`,
  `leg_blocked` (проверки с причинами), `fit_to_occupancy` (секции заново
  режутся по светофорам при каждой проверке), `release_route` и `releasing`
  (замыкание по приближению: 180 с, 60 с, 4 с, твёрдая и быстрая части от
  2026-12-10), `waiting_routes`, `step_segments` (отрезки `.rtsdb`),
  `open_signals`/`close_signals` (ручной юнит RTS выставляется открытым;
  sigscr его зажигает). Маршруты берутся из пяти мест: по именам
  светофоров, запрос карты (`preview_route`), маршруты без поезда, ручной
  маршрут RTS 0x4619, отрезки `.rtsdb`.
- **Размыкание** освобождает стрелку, когда хвост поезда ушёл за неё на
  30 м: не по секциям.
- **Пульты.** Текстовые команды в `server/src/console.cpp` (`route`,
  `junction`, `signal`, `segment`); сообщения пультов в `net/play.hpp`
  (`ConsoleRouteAsk`/`Answer`, `ConsoleWaitingRoute`, …); во вьюере
  `TrackControl` (географическая карта, меню), `ConsolePanel`;
  `trackmap::TrackMap` — только географическая. Все пульты равны: нет
  районов, нет ролей. Отказы — свободный текст плюс код 0/1/2.
- **Тик.** `GameServer::tick`: собственные поезда сервера, рассылка пультам,
  желаемые стрелки, отрезки, ожидающие маршруты, размыкание, таймеры
  размыкания, светофоры на накопителе 0,05 с по реальному `dt` (поезда идут
  по `dt × speed`), разницы юнитов и голов, звонок приближения. Один поток.
- **Редактор.** `editor::Host` (докинг, Edit/Play), `UndoStack`, `field_ui`
  (инспектор на рефлексии), компоненты `scene`; этапы пути и светофоров
  (4, 5 из `editor.md`) не построены.
- **Тесты.** `signal_test`, `server_test` (фикстуры `switch_track`,
  `throat_track`; `map_routes`, `section_hold`, `station_segments`,
  `approach_bell`, Кубань `content`), `track_test`, `path_test`; инструменты
  `signal-check`, `track-check`, `path-check`.

Пробелы, которые план закрывает: нет модели секций; глобальное состояние
стрелок пишется из шага поезда (против п. 6 «Владения состоянием» в
`net-protocol-v2.md`); две системы резервирования (пути ИИ и маршруты
сервера); мгновенные стрелки и разрозненные замыкания; нет таблицы
маршрутов, враждебности и охранных стрелок; размыкание не по секциям;
светофоры открываются через юниты RTS; шаг светофоров в реальном времени
против поездов в игровом времени; пульты без схемы, районов и ролей.

## Модули

| Модуль | Цель сборки | Зависит от | Что в нём |
|---|---|---|---|
| `core/` | `openrts_ids` (новая, INTERFACE, только заголовки) | — | постоянные 64-битные идентификаторы: `TrainId`, `CarId` (перенесены из `net/v2/ids.hpp`, где остаются псевдонимы), `IdCounter` |
| `signalling/api/` (новый) | `openrts_signalling_api` (INTERFACE, только заголовки) | ids | то, что нужно читателям и производителям снаружи: `Interval`, `TrainExtent`, `WorldKey`, интерфейс чтения `SignallingView` и его значения (`SignalAhead`, `CabReading`, `LitLights`, `Permission`, `Speed`, указатели, элементы данных) |
| `signalling/` (новый) | `openrts_signalling` | core, formats, simulation, signalling_api | модель инфраструктуры, занятость, централизация, родные правила и их движок, вывод, адаптеры стороны чтения (`rts_view`, `native_view`); без окна, без ImGui, без сети |
| `diagram/` (новый) | `openrts_diagram` (раскладка), `openrts_diagram_ui` (отрисовка, с UI) | core, signalling (только данные); ui, imgui для отрисовки | построитель раскладки схемы станции и её правки; отрисовка раскладки с живым состоянием в draw list ImGui |
| `simulation/` | `openrts_simulation` | + signalling_api | остаётся: `TrackNetwork`, поезда, `SignalSystem` RTS (режим RTS); теряет запись состояния стрелок из шага поезда; его читатели (КЛУБ, трафик, электронная карта) читают через `SignallingView`; поезда отдают свои `TrainExtent` |
| `trainplugin/` | `openrts_trainplugin` | + signalling_api | показания для DLL через `SignallingView` |
| `server/` | `openrts_server` | + signalling | держит один `signalling::World`; команды внутрь, изменения наружу; роли |
| `net/` | `openrts_net` | + ids | сообщения протокола v2 для сигнализации (`net/v2/signalling.hpp`), простые поля и идентификаторы; никогда не подключает `openrts_signalling` |
| `dispatch/` (новый) | `openrts_dispatch` | net, ui, imgui (без бэкенда), trackmap, audio, diagram_ui | окна пультов и их клиентская часть: сегодняшний пульт (Track control, панель пульта, игроки, чат, голос, вызов по радио, звонок), вынесенный из `viewer/src/`, затем родные окна; его принимают две программы |
| `arm/` (новый) | `openrts-arm` | dispatch, imgui_gl | АРМ отдельной программой: без 3D, без симуляции поездов, без моделей; только пульты, рисует OpenGL, без WebGPU («Отдельная программа») |
| `viewer/` | — | + dispatch | принимает те же окна: диспетчер через игровой клиент, как сейчас (`--mp-console`) |
| `editor/` | `openrts_editor` | + signalling, diagram_ui | редакторы светофоров и топологии как окна редактора |
| `signalling/route/` (новый) | `openrts_signalling_route` | signalling, signalling_derive, diagram, simulation, formats | настоящий маршрут как линия: пути, выведенные станции, их схемы и инфраструктура централизации одним вызовом (`build_route_line`) |
| `tools/signalling-check/` (новый) | `openrts-signalling` | signalling, diagram | отчёты вывода, золотые числа, раскладки в PNG, прогоны централизации по сценарию |

*Почему свой модуль, а не `simulation/interlocking`:* его подключают
сервер, вьюер (одиночная игра работает на том же серверном ядре),
редактор, инструменты и тесты; в `simulation` уже 44 исходника; у
централизации свой владелец и своя фаза («Владение состоянием»), и
отдельная библиотека делает это видимым. *Почему схема отдельно от
`trackmap`:* `trackmap` рисует настоящую геометрию сверху; схема —
вычисленная схематическая картинка; окну сервера и редактору может
понадобиться и то, и другое.

**Без циклов.** Связи идут в одну сторону:

```
openrts_ids ─┬─> openrts_net ──────────────────────────────┐
             └─> openrts_signalling_api ─> openrts_simulation ─> openrts_signalling ─┬─> openrts_server
                         │                       │                                    ├─> viewer, editor, tools
                         └─> openrts_trainplugin ┘                                    └─> openrts_diagram ─> openrts_diagram_ui ─> openrts_dispatch ─> viewer, openrts-arm
```

`simulation` и `trainplugin` знают сигнализацию только через абстрактный
`SignallingView` и простые типы `openrts_signalling_api`; адаптеры, которые
его реализуют (`rts_view` поверх `SignalSystem`, `native_view` поверх
`World`), живут в `openrts_signalling`, выше `simulation`, и передаются
вниз сервером или вьюером при старте. Ничто ниже `openrts_signalling` его
не подключает. *Проверяется:* тест (`openrts.deps`) читает вывод
`--graphviz` CMake при конфигурации и падает на любом цикле и на связи от
`openrts_simulation`, `openrts_trainplugin` или `openrts_net` к
`openrts_signalling` или `openrts_diagram`.

## Данные

### Файлы

- **`signalling.json5`**, в моде маршрута (пишет автор): режим
  (`rts` или `openrts`), национальный профиль (`cis`), вариант правил, отпечатки источников
  (`base`: sha1 TDB, файлов мира, sigcfg) и **только правки автора**,
  каждая с `was` (выведенным значением, которое она заменила). Правки
  схемы, районы управления, парки, имена и номера станций тоже живут
  здесь.
- **`signalling.derived.json5`**, его пишет вывод в кэш пользователя
  (никогда в мод): каждое выведенное значение с `from` (какое правило или
  какие данные его дали) и `doubts`. Автор его видит; игре он никогда не
  нужен (она выводит заново, если отпечатки не совпадают).
- **Шаблоны правил**, `signalling/data/<профиль>/*.json5` (сначала `cis`), встраиваются в
  бинарник при сборке (`cmake/embed_data.cmake` рядом с
  `embed_shaders.cmake`) и переопределяются файлом мода с тем же именем.
- **Личная раскладка** (собственные правки схемы диспетчера) в профиле
  пользователя, по маршруту и станции.

Выведенное значение, изменившееся под правкой, чей `was` больше не
совпадает, — конфликт в отчёте, его никогда не перезаписывают молча
(исследование Б: урок TSW и Zusi).

### Национальные профили (решено 2026-12-14)

Разработчик, 2026-12-14: «надо сделать чтобы СНГ было СНГ, а
япония была японией, и так с другими странами»; автоустановка маршрутов
из японского исследования для СНГ «по сути лишнее» и остаётся только
«отдельной настройкой где-то аж на сервере». Поэтому страны из
исследований не сводятся в один пульт: у маршрута один **профиль**, и
профиль приносит весь свой набор.

- **Где:** его называет `signalling.json5` (`profile: "cis"`), ставит автор
  маршрута; по умолчанию вывода — `cis`. Сервер его показывает и сменить не
  может. Шаблоны правил — по профилям, `signalling/data/<профиль>/`.
- **Что он решает:** показания и правила; функции централизации
  (автодействие, пригласительный, вспомогательный перевод…); роли и режимы
  станций; команды и экраны пульта; вид автоматики и значение по умолчанию
  настройки сервера ниже. В коде — `Profile`
  (`signalling/include/openrts/signalling/profile.hpp`), данные, которые
  читают централизация, сервер и пульты. Функция вне профиля не
  предлагается: её команда — отказ «нет в профиле», её экран не показан.
- **СНГ** (`cis`, единственный, который строят этапы 1–9): маршруты
  задают ДСП и ДНЦ (начало, конец, ПКМ); режимы станции — диспетчерское
  (ДНЦ, ДЦ), автономное и резервное (ДСП), местное управление горловин и
  стрелок по передаче ДНЦ; автодействие (синее основание); ГИД, который
  пишется сам; приказы ДНЦ и радио. Ни АВТО/РУЧН по направлениям, ни
  подсказок маршрутов (исследование Е §7: установка маршрутов по графику в
  системах СНГ не описана).
- **Япония** (`jp`, исследование Е): маршрутами управляет график (PRC):
  АВТО / РУЧН по станции, направлению и горловине, в РУЧН — подсказки
  «задать / отложить / пропустить», управление на станции (駅扱い),
  уведомления машинистам по правке графика с «Принял». Строится только с
  японским маршрутом; его экраны рисуются тогда же (образец — концепт В5
  исследования Е).
- **Другие страны** (исследование Д: Польша, Германия, Великобритания,
  США, ETCS/CBTC): каждая — свой профиль, когда будут исследование и
  маршрут.
- **Без смешения:** функция одного профиля никогда не появляется в
  другом; настройка сервера ниже сужает или расширяет только то, что
  разрешает профиль.

**Настройка сервера «Автоматика маршрутов»** (экран 48): три значения,
по умолчанию — из профиля:
- **выкл** (**по умолчанию в СНГ**, разработчик, 2026-12-14):
  маршруты задают только люди; на пустой станции поезда ждут у
  светофоров, маршруты на автодействии открываются по-прежнему; пустую
  станцию берёт ДНЦ (в ДЦ) или просит ДСП и получает её директивой ДНЦ
  (экран 23);
- **только пустые станции**: автоматика держит
  станции, которые никто не взял; станция у ДСП или ДНЦ — только их,
  автоматика там маршрутов не задаёт и не подсказывает; человек, взявший
  пустую станцию, берёт её целиком, заявки автоматики на ней снимаются;
- **разрешена**: ещё и на станции у человека, в виде профиля. СНГ: тот,
  кто держит станцию, поручает автоматике поезда (один, несколько или все)
  и забирает любой в любой момент (экраны 15, 30, 33); АВТО/РУЧН и
  подсказок по-прежнему нет. Япония: АВТО/РУЧН по направлению и
  горловине, как PRC (японское значение по умолчанию).

В любом виде автоматика — клиент той же централизации, что и пульты
(исследование Е §10.2): её маршруты проверяются как любые.

### Ключи (как правка называет объект)

Правки и сохранённое состояние называют объекты ключами, которые переживают
пересборку:
- светофор: тайл мира + UiD объекта мира и отпечаток его места (узел,
  смещение, направление), чтобы заметить сдвинутый объект;
- стрелка: её номер (по правилу СНГ или от автора), хранится один раз
  вместе с местом её стрелочного узла;
- путь: его номер из метки пути, `.rtsdb`, платформ или сгенерированный;
- маршрут: имена его концов + ключи его стрелок с положениями;
- станция: её имя (нормализованное: регистр, латинские двойники — в
  кириллицу).
Плюс хэш топологии станции, чтобы отличить «пересобрано так же» от
«изменилось».

Идентификаторы времени игры (`SectionId`, `RouteId`, …) — плотные индексы,
которые даёт сборка, постоянные в пределах одной сборки одного маршрута;
они идут по сети, ключи — в файлы. Два вида идентификаторов — не индексы:
- **`TrainId`**, постоянный 64-битный номер поезда протокола v2
  (`core/ids.hpp`), — в каждом интерфейсе, который называет поезд; никогда
  не 32-битное число.
- **`RouteInstanceId`**, 64-битный, выдаётся один раз на каждую установку
  маршрута и больше никогда за жизнь мира (`IdCounter`, хранится в
  сохранениях). `RouteId` называет маршрут таблицы (его определение);
  `RouteInstanceId` — одну его установку, от запроса до конца. Повторная
  установка того же маршрута или новое замыкание по автодействию после
  поезда даёт новый экземпляр; экземпляры одного включения автодействия
  имеют общую серию `series` (id первого экземпляра).

### Инфраструктура (неизменна после сборки)

`include/openrts/signalling/infrastructure.hpp`:

```cpp
namespace openrts::signalling {

enum class SectionId : std::uint32_t {};
enum class SwitchId  : std::uint32_t {};
enum class SignalId  : std::uint32_t {};
enum class RouteId   : std::uint32_t {};
enum class StationId : std::uint16_t {};
enum class StretchId : std::uint16_t {};
enum class DistrictId: std::uint16_t {};
enum class ParkId    : std::uint16_t {};

struct Interval { std::uint32_t node; float from_m, to_m; };   // на векторном узле TDB

enum class JointKind : std::uint8_t { signal, fouling, stretch_border, authored };
struct Joint { simulation::TrackLocation at; JointKind kind;
                bool out_of_gauge{}; };        // негабаритный: рисуется красным (по секциям или от автора)

enum class SectionKind : std::uint8_t { track, switch_area, block };   // глухое пересечение: Infrastructure::crossings
struct Section {
    SectionId id; std::string name;            // "9-11СП", "3П", "1П" (блок-участок: "1П-2")
    SectionKind kind;
    std::vector<Interval> intervals;
    std::vector<SwitchId> switches;
    StationId station{}; StretchId stretch{}; DistrictId district{};
    AlsCoding als;                              // кодируется или нет, несущая
    bool out_of_gauge_with_neighbours{};        // негабаритная
};

struct Switch {
    SwitchId id; std::uint32_t junction_node; std::string number;
    float throw_s;                              // у каждой стрелки своё; по умолчанию — из настроек
    std::optional<std::uint16_t> pair;          // спаренная группа, переводится по очереди
    std::array<SectionId, 1> section;
    bool movable_frog = false;                  // необязательно, ставит только автор: подпись «N/NС»
};

struct VariantPoint {                           // вариантная кнопка «В4»: белая точка и её имя
    VariantPointId id; std::string name;        // нумерация в пределах станции
    SectionId section; float at;                // где на куске пути; ни светофора, ни изостыка
};

enum class Function : std::uint16_t {          // набор: один светофор может быть несколькими
    entry = 1, exit = 2, route = 4, block = 8, shunting = 16,
    protection = 32, repeater = 64, distant = 128, barrier = 256 };
struct Lens { char letter; char index; Colour colour; glm::vec3 model_pos; LensKind kind; };
struct SignalPoint {
    SignalId id; WorldKey key; simulation::TrackLocation at;
    std::string name;                           // литера; сгенерированные помечены
    std::uint16_t functions;
    bool wrong_track = false;                   // входной с неправильного пути (НД, ЧД): слева по ходу своих поездов
    std::vector<Lens> lenses;                   // все головы модели, объединённые по месту
    std::vector<Indicator> indicators;          // маршрутные указатели, пригласительный огонь
    StationId station{}; StretchId stretch{};
    std::uint16_t rules;                        // индекс в таблицах правил
};

enum class RouteKind : std::uint8_t { train, shunting, invitation };
enum class RouteClass: std::uint8_t { reception, departure, through, transfer, shunting };
struct SwitchSetting { SwitchId sw; bool minus; };
struct RouteEnd { enum Kind : std::uint8_t { signal, track_stop, no_switch_section,
                  dead_end, siding, clear_out } kind; SignalId signal{}; SectionId section{}; };
struct Route {
    RouteId id; RouteKey key; std::string name;  // "Н-3П", "Ч1-ЧД"
    RouteKind kind; RouteClass cls;
    SignalId start; RouteEnd end;
    std::vector<SectionId> sections;            // по порядку
    std::vector<SwitchSetting> switches;
    std::vector<VariantPointId> variants;       // вариантные кнопки, которые он проходит, по порядку
    std::vector<SwitchSetting> flank;           // выводятся (правило Zusi), правятся
    std::vector<SectionId> approach;
    std::vector<SectionId> out_of_gauge;        // должны быть свободны, не замыкаются
    SpeedClass speed; std::uint32_t length_m;
    bool variant{}, wrong_track{}, through_allowed{}, auto_working_allowed{},
         invitation_allowed{};
    char indicator{};                           // знак маршрутного указателя
};

struct Station  { StationId id; std::string name; std::string esr;
                  std::vector<SignalId> border; std::vector<Track> tracks;
                  std::vector<ParkId> parks; };
struct Track    { std::string number; std::vector<SectionId> sections;
                  std::uint32_t useful_m; ParkId park{}; };
struct Park     { ParkId id; StationId station; std::string name; };
struct District { DistrictId id; std::string name; std::vector<StationId> stations;
                  /* плюс явные секции/стрелки для разделённых станций */ };
enum class Block : std::uint8_t { ab3, ab4, pab, also, none };
struct Stretch  { StretchId id; StationId a, b; std::vector<StretchTrack> tracks; };
struct StretchTrack { Block block; bool two_way; std::vector<SectionId> blocks;
                      std::vector<SignalId> signals_ab, signals_ba; };

struct Infrastructure {
    std::vector<Joint> joints; std::vector<Section> sections; std::vector<Switch> switches;
    std::vector<SignalPoint> signals; std::vector<Route> routes;
    std::vector<Station> stations; std::vector<Park> parks;
    std::vector<District> districts; std::vector<Stretch> stretches;
    Csr<RouteId, RouteId> conflicts;            // общая секция, стрелка против, встречный
    Csr<SectionId, RouteId> routes_by_section;
    Csr<SwitchId, RouteId> routes_by_switch;
    Csr<NodeId, SectionId> sections_by_node;    // поиск занятости
    Dependencies depends;                       // объект -> зависимые светофоры (движок)
    std::uint64_t hash;                         // от всего выше; проверяется при входе
};
}
```

### Состояние во время игры

`include/openrts/signalling/state.hpp`; принадлежит `World`, пишется только
в его фазе:

```cpp
enum class RouteInstanceId : std::uint64_t { none = 0 };
enum class Occupancy : std::uint8_t { free, occupied, unknown };
struct SectionState {
    std::uint32_t rev;                          // растёт с каждым её изменением
    Occupancy occupancy; RouteInstanceId locked_by{}; bool lock_forward{};
    float release_left_s{};                     // идёт размыкание с выдержкой
    bool blocked{}, closed{}, false_occupancy_mark{};
};
enum class Position : std::uint8_t { plus, minus, moving, lost };
struct SwitchState {
    std::uint32_t rev;
    Position position; bool target_minus{}; float moving_left_s{};
    RouteInstanceId locked_by{}; bool blocked{}, local{}, run_through{};
};
enum class Phase : std::uint8_t { requested, waiting, locked_preliminary, locked_full,
    throwing, open, closed_by_train, releasing, cancelling, ended, refused };
struct RouteInstance {
    RouteInstanceId instance; RouteId route; RouteInstanceId series{};
    std::uint32_t rev;
    Phase phase; Reason why; Actor by; std::uint64_t command;
    float timer_s{}; bool auto_working{}; TrainId train{};
};
struct SignalState { std::uint32_t rev; Indication shown; std::uint16_t row;
                     double recheck_at{}; bool unsettled{}; bool rule_failed{}; };
struct StretchState { std::uint32_t rev; bool forward; bool changing{}; std::uint8_t consent{}; }; // на путь перегона
struct State {
    std::uint64_t epoch;                        // сборка и запуск этого мира (репликация)
    std::uint64_t seq;                          // номер тика, +1 на каждый опубликованный тик
    std::vector<SectionState> sections; std::vector<SwitchState> switches;
    std::vector<SignalState> signals; std::vector<StretchState> stretches;
    std::vector<RouteInstance> routes;          // живые экземпляры, отсортированы по id экземпляра
    Counters responsible;                       // по станции и виду
};
```

`rev` растёт с каждым изменением своего объекта: токены подтверждения и
журнал называют ревизии, которые они видели. `false_occupancy_mark` — поле
про запас (неисправности позже). «Нет данных» — состояние клиента, никогда
не сервера.

**Неизвестная занятость — это занятость, и даже больше.** Секция
`unknown`, когда сервер не может сказать: поезд игрока, чьё положение не
приходило дольше, чем позволяет экстраполяция (сейчас 5 с), протяжённость
поезда вне графа, первый тик после загрузки мира, пока поезда не
расставлены. Секция `unknown` считается занятой при каждой проверке (через
неё не замыкается ни один маршрут, ни один ограждающий её светофор не
разрешает, по ней не передаётся код АЛС); при посекционном размыкании она
никогда не освобождает секции маршрута (размыкание ждёт, пока она станет
достоверно свободной); размыкание с выдержкой над ней не истекает.
Свободной (`free`) она становится только по свежей протяжённости, которая
её не накрывает.

## Интерфейсы

### Команды и ответы

`include/openrts/signalling/commands.hpp`. Один API для ДСП, ДНЦ,
автоматики, текстовой консоли, MCP редактора и тестов:

```cpp
struct Actor { std::uint32_t user; std::uint64_t session; Role role;
               std::vector<DistrictId> districts; };
enum class Role : std::uint8_t { dsp, dnc, admin, automation, server };

struct SetRoute    { SignalId start; RouteEnd end; std::vector<VariantPointId> via;
                     RouteKind kind; bool queue_if_waiting = true; };
struct CancelRoute { RouteInstanceId instance; };
struct ArtificialRelease { std::vector<SectionId> sections; };      // ответственная
struct ThrowSwitch { SwitchId sw; bool minus; bool auxiliary = false; }; // вспомогательный: ответственная
struct Block       { ObjectRef object; bool on; };                   // светофор, стрелка, секция
struct Invitation  { SignalId signal; SignalId end; bool held; };   // «ПС», ответственная; горит, пока держат: клиент повторяет, пропуск — гаснет
struct ChangeDirection { StretchId stretch; std::uint8_t track; bool auxiliary = false; }; // ДСП отправления
struct GiveConsent { StretchId stretch; std::uint8_t track; bool on; };        // ДСП приёма
struct CloseTrack  { SectionId section; bool closed; };              // открытие: ответственная
struct SetAutoWorking { RouteInstanceId instance; bool on; };   // выключение: вся его серия
struct SetAutomation  { DistrictId district; bool odd; bool automatic; }; // только jp: АВТО/РУЧН
struct GiveToAutomation { StationId station; std::vector<TrainId> trains; bool all; bool take_back; }; // cis, «разрешена»
struct Handover    { DistrictId district; std::uint32_t to_user; Role to_role; bool when_free; };
struct RequestControl { DistrictId district; };             // «Запрос управления» ДСП к ДНЦ
struct AcceptControl  { DistrictId district; bool accept; }; // «Принять» ДСП после директивы ДНЦ (Handover)
struct Reopen      { SignalId signal; };

using CommandBody = std::variant<SetRoute, CancelRoute, ArtificialRelease, ThrowSwitch,
    Block, Invitation, ChangeDirection, GiveConsent, CloseTrack, SetAutoWorking, SetAutomation,
    GiveToAutomation, Handover, RequestControl, AcceptControl, Reopen>;
struct Command {
    std::uint64_t id; Actor actor; CommandBody body;
    std::string reason;                          // обязательна для ответственных
    std::uint64_t confirm{};                     // токен первого подтверждения
    std::uint64_t seen_seq{};                    // состояние, которое видел отправитель (для журнала)
};

enum class Outcome : std::uint8_t { done, queued, waiting, refused, needs_confirmation };
struct Reason { ReasonCode code; ObjectRef subject; ObjectRef by; float eta_s = -1; };
struct Reply  { std::uint64_t command; Outcome outcome; std::vector<Reason> reasons;
                std::uint64_t confirm_token{}; RouteInstanceId instance{}; };
```

`ReasonCode` — один словарь (`signalling/reasons.hpp`), каждый код —
русская строка `tr()` со своими объектами: «враждебный маршрут %s через %s»,
«стрелка %s замкнута маршрутом %s», «секция %s занята (поезд %s)», «ждёт
направления перегона %s», «пропускает поезд %s», «нет пути из %s в %s»,
«не ваш район: %s (управляет %s)», … Пульты, журнал и тесты показывают
одни и те же слова.

**Опоздавшие команды.** Команда называет экземпляр, над которым действует,
никогда не «маршрут от этого светофора». Отмена (или выключение
автодействия) для экземпляра, который уже кончился, отвергается: «маршрут
уже закончился», и ответ называет живой экземпляр той же серии, если
автодействие его создало, так что пульт предлагает отменить его: отмена,
опоздавшая на тик, никогда не отменяет маршрут, заданный после неё.
Выключение автодействия действует на всю серию. Команды применяются в том
тике, в котором пришли, в стабильном порядке (тик получения, затем id
команды).

**Ответственные команды** идут в два шага. Первая `Command` (без токена)
ничего не меняет: сервер проверяет её так, будто собирается выполнить, и
отвечает `needs_confirmation` с тем, что произойдёт, и токеном. Токен —
случайное 64-битное число, которое хранится **на сервере** в таблице
вместе с:
- пользователем и его сессией входа (`Actor::user`, `Actor::session`);
- командой: её видом и хэшем всех её аргументов;
- хэшем инфраструктуры и ревизиями (`rev`) каждого объекта, которого
  касается команда, какими их видела проверка;
- сроком (30 с) и отметкой «использован».

Вторая `Command` несёт токен и причину. Она выполняется, только если токен
существует, не использован, не просрочен, выдан тому же пользователю в той
же сессии для команды того же вида с теми же аргументами и хэш
инфраструктуры тот же; затем **каждое условие проверяется заново на
текущем состоянии**, а также роль и район инициатора. Если ревизия
затронутого объекта изменилась после выдачи токена (секция занята, через
неё задан маршрут), сервер не выполняет команду: он снова отвечает
`needs_confirmation` с новым токеном и новыми последствиями («состояние
изменилось — подтвердите заново»). Токен одноразовый и умирает вместе со
своей сессией. Счётчик растёт, а журнал пишет (инициатор, причина,
увиденные ревизии, исход) только при выполнении.

### Централизация

`include/openrts/signalling/interlocking.hpp`:

```cpp
struct Settings {
    float switch_throw_s = 1.0f;     // (по умолчанию) пользователь, 2026-12-13; «реалистично»: 3 / 6 спаренная
    float cancel_free_s = 4.0f, cancel_train_s = 180.0f, cancel_shunting_s = 60.0f;
    float invitation_beat_s = 0.5f;  // повторы удержания от клиента; нет столько — гаснет
    float manual_set_timeout_s = 0;  // 0: ручная очередь хранит запросы (по умолчанию); 40: как в жизни
    bool  sectional_release = true;  // двухступенчатый критерий
    std::uint16_t max_routes_per_signal = 64;
};

struct Preview { std::vector<Route> candidates; std::vector<Reason> blocking; };

class Interlocking {
public:
    Interlocking(const Infrastructure&, const Settings&);
    Preview preview(const SetRoute&, const State&) const;          // ничего не меняет; любой поток
    void apply(std::span<const Command>, const OccupancySnapshot&,
               State&, ChangeLog&, std::vector<Reply>&);           // последовательная фаза
    void step(double dt_game, const OccupancySnapshot&, State&, ChangeLog&); // таймеры
};
```

Жизнь маршрута, каждый шаг — функция со своим тестом:
1. **Запрос** (`SetRoute`): кандидаты из таблицы по началу, концу и
   нажатым вариантным кнопкам, по порядку (маршрут проходит каждую); нет ни
   одного — отказ «нет пути» (что делает МПЦ, если вариант не собирается,
   спросили; отказ с причиной — предположение). Несколько — основной, если
   вариантная кнопка не выбирает другой.
2. **Проверка** (`check_route`): секции свободны от других маршрутов и по
   направлению; стрелки свободны или стоят как надо и не заблокированы;
   охранные стрелки можно установить; негабаритные секции свободны; нет
   заданного враждебного маршрута; направление перегона; занятость по виду
   (поездной: свободно до конца; маневровый: может быть занято дальше
   первой секции; пригласительный: путь приёма может быть занят). Что-то
   освободится — `waiting` с причинами и оценкой; невозможно никогда —
   `refused`.
3. **Замыкание** (`lock_route`), все ресурсы сразу или ни одного:
   `preliminary`, если участок приближения свободен, `full`, если занят.
4. **Перевод** каждой стрелки, которая не на месте, за её время; спаренные
   группы по очереди; пока стрелка идёт, она `moving` (нет контроля).
   Маршрут ждёт.
5. **Открыт**: начальному светофору дано разрешение. Потеря условия (занята
   секция впереди на поездном маршруте, стрелка потеряла контроль) его
   закрывает; маршрут остаётся замкнутым. Закрытый светофор сам снова не
   открывается (кроме автодействия); его открывает `Reopen`.
6. **Закрыт поездом**: светофор поездного маршрута закрывается, когда
   проходит голова; маневровый — когда проходит хвост (исследование А
   §2.5).
7. **Посекционное размыкание**, двухступенчатое: секция освобождается,
   когда поезд занял её **и** следующую, а затем покинул её; в порядке
   маршрута; «мигающая» секция не освобождается раньше времени.
8. **Кончился**, когда освободилась последняя секция. При автодействии
   маршрут сразу замыкается снова как **новый экземпляр** той же серии; id
   старого экземпляра никогда не используется повторно.

**Отмена** (`CancelRoute`): участок приближения свободен → через
`cancel_free_s`; занят → `cancel_train_s` / `cancel_shunting_s`;
**прерывается**, если занимается секция за светофором (поезд проследовал
светофор); через несколько районов — часть каждого района отменяет его
распорядитель.
**Искусственное размыкание** секций: подготавливается, затем выполняется
группой, с выдержкой как у отмены, прерывается открытием светофора по
маршруту через них. На пульте (движенец, 2026-12-14): полоса отменённого
маршрута остаётся до конца выдержки, его светофор перекрыт сразу; секции
искусственной разделки мигают, пока не разомкнутся.

### Занятость

`include/openrts/signalling/occupancy.hpp`:

```cpp
struct TrainExtent { TrainId train; std::vector<Interval> intervals;
                     bool certain = true; };    // false: её секции становятся unknown
class OccupancyBuilder {
public:
    explicit OccupancyBuilder(const Infrastructure&);
    // Из протяжённостей поездов, какими они были в конце фазы поездов.
    void build(std::span<const TrainExtent>, State&, ChangeLog&) const;
};
```

Он заменяет скрытую занятость `SignalSystem` и `GameServer::Impl::extent`.
Фаза поездов ничего глобального не пишет: она выдаёт `TrainExtent` (и
проходы стрелок — командами, ниже).

### Правила и движок

`include/openrts/signalling/rules.hpp`:

```cpp
// В openrts_signalling_api (они нужны читателям):
enum class Permission : std::uint8_t { stop, stop_permissive, on_sight, proceed };
struct Speed { std::uint16_t kmh = 0xFFFF; std::uint8_t cls = 0; };  // 0xFFFF: без ограничения
struct SpeedRange { Speed low, high; };
// Указатель рядом с огнями: маршрутный указатель, цифровое табло, указатель
// скорости, стрелка, текст. Виды добавляются без изменения структуры.
enum class DisplayKind : std::uint8_t { route_letter, route_number, speed_digits,
                                        arrow, text /* позже ещё */ };
struct Display { std::uint8_t slot; DisplayKind kind; bool flashing;
                 std::uint32_t number; std::string text; };
// Локомотивная сигнализация: система (сейчас АЛСН; другие позже), её код и несущая.
struct CabCode { std::uint16_t system; std::uint16_t code; std::uint16_t carrier; };
// Данные для бортовых систем, которых огни не несут (целевая скорость и
// расстояние, уклон, состояние пути, телеграмма): типизированные элементы под
// ключами, которые регистрирует система. СНГ в первой версии не использует ни одного.
struct DataItem { std::uint16_t key; std::variant<std::int64_t, double, std::string,
                  std::vector<std::byte>> value; };

// В openrts_signalling (rules.hpp):
struct NextSignal { Permission permission; Speed speed; SpeedRange range;
                    float distance_m; bool failed, diverging; };
struct Situation {
    std::uint16_t contract = 1;         // версия этой структуры, под которую написано правило
    std::uint16_t functions;
    std::optional<RouteView> route;     // вид, класс, разрешён, на боковой путь, неправильный путь,
                                        // скорость и длина её действия, указатели, конец
    bool approach_occupied;
    std::uint8_t free_blocks;           // с потолком: 2 при АБ-3, 3 при АБ-4
    NextSignal next_main, next_any;
    bool stretch_forward; bool invitation; std::uint32_t lamp_faults;
    std::span<const DataItem> extra;    // входы других систем (для СНГ пока нет)
};
struct Indication {
    Permission permission; Speed speed_here; SpeedRange next_range;
    std::uint32_t lit, flashing;        // бит на линзу
    small_vector<Display, 2> displays;  // маршрутные указатели, цифровые табло
    small_vector<CabCode, 1> cab;       // коды для секций перед ним
    small_vector<DataItem, 0> data;     // для бортовых систем (для СНГ пока нет)
    std::uint8_t rts_aspect;            // SIGASP для DLL и ЭК, выводится
    std::uint16_t row;                  // подошедшая строка, для «почему»
    double recheck_at = 0;              // таймер (фаза мигания, повтор удержания пригласительного)
};
class Rules { public: virtual ~Rules() = default;
    virtual Indication evaluate(const SignalPoint&, const Situation&) const = 0; };
std::unique_ptr<Rules> cis_rules(const RuleTables&);           // строки: побеждает первая подходящая
```

*Почему так:* маршрутные указатели (буквы, цифры), цифровые табло,
указатели скорости, другие системы локомотивной сигнализации и данные
бортовому оборудованию — это новые `DisplayKind`, системы `CabCode` и
ключи `DataItem`, а не новые поля; правило объявляет, что оно читает и
пишет, а версия контракта отличает старые правила от новых. ETCS, ATC и
другие системы сейчас **не** строятся; первая версия заполняет `displays`
маршрутными указателями СНГ, `cab` — кодами АЛСН, а `data` и `extra`
оставляет пустыми.

Таблицы СНГ — строки `condition → lenses, meaning, speed, ALS code` по
шаблонам: `cis.entry`, `cis.exit`, `cis.route`, `cis.block.ab3`,
`cis.block.ab4`, `cis.shunting`, `cis.repeater`, `cis.barrier`, с
вариантами для АЛСО и со световой полосой. Светофор, у которого нет линзы,
нужной строке, получает замену по ИСИ и сообщает об этом. Показание RTS
выводится из (смысл, код АЛС); строка, которая с ним расходится, —
диагностика. Команда ДСП — вход правила (`invitation`, заблокирован),
никогда не перезапись выхода («принудительный стоп» Open Rails ломал
соседей).

`include/openrts/signalling/engine.hpp`:

```cpp
class SignalEngine {
public:
    SignalEngine(const Infrastructure&, const Rules&);
    void mark(const ChangeLog&);        // обратный индекс: изменения -> грязные светофоры
    // Раунды над неизменным снимком: грязные светофоры вычисляются (параллельно,
    // если дан пул), применяются по возрастанию id; не больше max_rounds.
    void run(const State& snapshot, State&, ChangeLog&, JobPool* = nullptr);
};
```

Пробуждение только при изменении состояния (секция свободна ↔ занята,
замкнута ↔ разомкнута, положение стрелки, фаза маршрута, сводка соседа,
которую светофор читает, таймер из минимальной кучи `(tick, id)`), никогда —
по геометрии.

**Безопасный отказ.** Правило для любого отказа: светофор никогда не
держит и не показывает разрешающее показание, которого не дало законченное
успешное вычисление в последнем раунде этого тика. Поэтому:
- **Нет сходимости:** светофоры, которые после `max_rounds` всё ещё
  грязные, показывают своё самое запрещающее показание (`stop`, огни по
  строке «стой» правил, без кода АЛС, показание RTS STOP), с отметкой
  `unsettled` (не сошёлся); в следующем тике они вычисляются снова; соседи,
  которые их читают, видят `stop` (что может их успокоить); диагностика
  «светофор колеблется» — раз в минуту на светофор.
- **Ошибка правила** (таблица C++, не дошедшая ни до одной строки, ошибка
  или исключение Luau): этот светофор показывает `stop`, как выше, с
  отметкой `rule_failed`, с ошибкой в журнале; после 3 ошибок за минуту
  его правила выключаются до перезагрузки файла (он остаётся на `stop`;
  централизация работает, и пригласительный остаётся возможным).
- **Правило сверх бюджета** (Luau: инструкции и время на одно вычисление):
  останавливается, считается ошибкой. У самого движка бюджета на тик нет —
  ради безопасности: каждый грязный светофор вычисляется каждый тик
  (таблицы C++ дёшевы); лимит работы за тик (этап 1) относится к командам,
  никогда к пересчёту светофоров.
- **Неизвестная занятость:** как занятость (выше), так что правила видят
  закрытую секцию впереди.

### Мир и его фаза

`include/openrts/signalling/world.hpp`, единственный объект, который держит
сервер:

```cpp
class World {
public:
    static std::unique_ptr<World> build(const BuildInput&, Report&);  // вывод + правки
    const Infrastructure& infrastructure() const;
    const State& state() const;                     // опубликованный снимок
    void submit(Command);                           // в очередь; применяется в следующем тике
    Preview preview(const SetRoute&) const;
    // Последовательная фаза тика, после фазы поездов (ниже).
    void tick(double dt_game, std::span<const TrainExtent>, TickOutput&);
};
struct TickOutput { ChangeLog changes; std::vector<Reply> replies;
                    std::vector<JournalEntry> journal; };
```

`World::tick` идёт после того, как поезда сдвинулись в этом тике, в таком
порядке:
1. **Занятость** по `TrainExtent` этого тика (`OccupancyBuilder`): самые
   свежие положения.
2. **Ход**: что поезда и время сделали с заданными маршрутами, на этой
   занятости: светофоры, закрытые за головами (и хвостами), посекционное
   размыкание, перевод стрелок, таймеры (отмена, размыкание),
   пригласительный, который перестали держать.
3. **Команды**, в стабильном порядке, каждая проверяется и применяется на
   состоянии после 1 и 2: проверка маршрута видит занятость, которую поезда
   только что создали, и только что разомкнутые секции; команды, пришедшие
   в течение тика, ждут этой точки.
4. **Светофоры** раундами (движок), на состоянии после 3.
5. **Выведенное**: коды АЛС по секциям, точечные устройства.
6. **Публикация**: снимок (двойной буфер) с `seq + 1` и отсортированный
   список изменений.

Поезда следующего тика читают опубликованный здесь снимок: поезд никогда
не видит наполовину собранного состояния, а светофор, закрывшийся на шаге
2 или 4, в следующем тике видят закрытым все поезда. Список изменений
отсортирован по (вид, id) и служит сразу грязным входом движка и
репликацией протокола v2.

### Сторона чтения

`include/openrts/signalling/view.hpp`, один интерфейс для всех читателей
(сейчас восемь читателей берут головы RTS напрямую):

```cpp
class SignallingView {
public:
    virtual ~SignallingView() = default;
    virtual void ahead(TrainId train, float max_m, std::vector<SignalAhead>&) const = 0;
    virtual CabReading cab(TrainId train) const = 0;          // CabCode, элементы данных, почему нет
    virtual void lights(WorldKey, LitLights&) const = 0;      // что рисовать на светофоре
    virtual void events(TrainId train, std::vector<PointEvent>&) const = 0;
};
std::unique_ptr<SignallingView> rts_view(const simulation::SignalSystem&);
std::unique_ptr<SignallingView> native_view(const World&);
```

`SignalAhead` несёт расстояние, разрешение, скорость, указатели, показание
RTS и id светофора; светофор с отметкой `unsettled` или `rule_failed`
читается как `stop`. На него переводятся читатели: пользователи
`SignalSystem::ahead/positions` (взгляд вперёд, проезд запрещающего),
`trainplugin/dll_world.cpp`, `simulation/klub.cpp`, `electronic_map`,
`traffic`, `viewer/signal_view.cpp`, `trackmap`, отправитель 0x460C. В
режиме RTS `CabReading` берётся из показания, как сейчас делает КЛУБ (с
этапа 2а — код участка, на котором стоит поезд); что с ним делать, решает
логика поезда (дело пользователя).

### Вывод

`include/openrts/signalling/derive.hpp`, конвейер чистых шагов, у каждого
свои строки отчёта:

1. отпечатки источников (TDB, мир, sigcfg, `.rtsdb`, метки);
2. мачты светофоров из объектов Signal мира: линзы из **всех** SIGNAL_HEAD
   модели, объединённых по месту (3 см по x и y, 12 см по z), с именами
   Y1, Y2, W1…; многоцветные линзы; световые полосы; указатели из
   присоединённых объектов со шрифтами `T_Head_Route_*`; стойки
   пригласительных присоединяются к мачте; логические головы (Always, Stop,
   `_Back`, `T_Route`) отбрасываются; щиты АЛСО — как границы блок-участков
   без огней; алфавиты имён типов нормализуются;
3. привязка голов к элементам TDB и направлениям;
4. станции, пути, парки из меток путей (свой для маршрута шаблон с группами
   станция, путь, парк), `.rtsdb`, таблица псевдонимов; «%…» (САУТ) и
   «о.п.» — не станции;
5. перегоны между входными светофорами станций; вид блокировки по
   светофорам (Y/G → АБ-4, щиты → АЛСО, нет проходных → ПАБ или ничего);
6. функции в порядке доверия: цвета линз → **значения** `UnitFlags` в
   `.rtsdb` (1 — входной, 4 — автоматический, 5 — входной на автодействии;
   первый план читал их как биты) → описания подобъектов → топология →
   маршруты `.rtsdb` → имя как проверка; безымянным светофорам имена
   генерируются по правилам СНГ и помечаются; входной на границе станции,
   смотрящий против правильного направления своего пути, — входной с
   неправильного пути (`wrong_track`; НД, ЧД по правилу СНГ, если без
   имени);
7. изостыки и секции (светофоры, предельные столбики, границы перегонов);
8. маршруты в два уровня: элементарные от каждого светофора по его
   направлению до каждого конца его вида (с ограничением длины и числа
   стрелок, лимит на светофор), затем вариантные и составные; охранные
   стрелки по правилу Zusi; враждебность; каждый станционный маршрут
   `.rtsdb` должен найтись (проверка);
9. строки правил из шаблонов по функции и линзам;
10. проверки и сомнения.

Золотые числа для тестов (исследование В): Кубань — 56 входных, 76
проходных, 341 маневровый светофор, функции совпадают у 698 из 746;
Успенск — 836 из 878.

### Схема

`include/openrts/diagram/layout.hpp`:

```cpp
namespace openrts::diagram {
struct Slice;                        // станция или парк, отрезанные по входным светофорам
struct Edit { Key object; EditKind kind; int amount; };   // вверх/вниз, сдвиг, скрыть, подпись, выход
struct Layout {                      // сетка: ряды — пути, столбцы — вдоль
    std::vector<TrackLine> tracks; std::vector<SwitchGlyph> switches;
    std::vector<SignalGlyph> signals; std::vector<Label> labels;
    std::vector<Stub> stubs;         // выходы на перегоны и свёрнутые парки
    int columns, rows; std::uint64_t hash;
};
Slice slice(const signalling::Infrastructure&, StationId, std::optional<ParkId>);
Layout build(const Slice&, std::span<const Edit>, Report&);
}
```

Построитель (исследование Г): километраж по топологии; ряды по правилам СНГ
(локальная проверка, DAG и самый длинный путь, главные пути I/II тянутся к
середине); столбцы по разностным ограничениям (кратчайшие пути, SPFA);
один проход, убирающий пересечения в горловинах; равенство решается по
(s, id); никогда не глобальные координаты для порядка поперёк (неверно на
станции в кривой). Без решателя: ограничения — разности, самого длинного
пути достаточно. Правки — ограничения, а не координаты; о правке, чей
объект пропал, сообщается. Вид парка — вырез из раскладки станции с
заглушками к свёрнутым паркам. Раскладка вычисляется на клиенте
(детерминированно; не передаётся).

`include/openrts/diagram/draw.hpp` (`openrts_diagram_ui`):

```cpp
struct LiveState;                    // секции, стрелки, светофоры, маршруты, поезда по id
enum class Style : std::uint8_t { arm, relay };
struct Interaction { std::optional<Pick> hover, clicked, right_clicked; };
void draw(ImDrawList*, const Layout&, const LiveState&, Style, const DrawOptions&, Interaction&);
```

Цвета стиля `arm` (движенец из тестеров, 2026-12-13): заданный поездной
маршрут — зелёный, маневровый — жёлтый, занятость пути и секций —
красный, свободность — серый; занятость пути или секции показывается в
пределах её светофоров (тот же движенец): у каждого светофора
изолированный стык — граница рельсовых цепей, поэтому секции на схеме
кончаются у светофоров. Изостык — короткая белая поперечная черта на пути
(на съезде или ответвлении она повёрнута вместе с путём, перпендикулярно
ему, а не стоит вертикально: тот же движенец, 2026-12-14),
негабаритный — красная («Да, красный — негабаритный»). На образцовой
станции в стрелочной секции одна стрелка, изостык посередине съезда между
двумя стрелками (5СП и 7СП, а не 5-7СП): секция из двух стрелок горела
сразу на три пути («надо добавить изостыков. А то у тебя сразу на три пути
участок горит», тот же движенец, 2026-12-14). Занятая (или ложно
занятая) стрелочная секция горит красным только по положению своей
стрелки: корень и ветвь, куда переведена; другая ветвь серая, с разрывом
(«Стрелка при занятости или ложной занятости горит только в том
направлении, в котором переведена!», тот же движенец). Обе ветви красные —
занятость при потере контроля стрелки (или взрезе); у стрелки без контроля
на свободной секции — красный кружок, в нём красный «!» («Только в
кружке должен быть еще нарисован красный восклицательный знак», тот же
движенец). Фото настоящего
пульта МПЦ (от того же движенца)
показывает то же: маневровый маршрут жёлтый, занятые секции в нём красные.
Картинки экранов нарисованы в этих цветах (перерисованы 2026-12-13;
маневровый маршрут — одна жёлтая линия, а не двойная белая). Поездной
маршрут идёт зелёной полосой сквозь свои стрелки и сквозь маршрутный
светофор внутри станции (как НМ1 на пути IП на фото МПЦ; в данных —
`Function::route`); маршрутный горит зелёным, как любой, и рисуется как
любой поездной светофор на своём пути.

Стрелки (тот же движенец, по экрану 01): номер стрелки стоит рядом с ней,
а не через путь и не у соседней; у каждой стрелки есть нормальное
(плюсовое) и переведённое (минусовое) положение (плюс — на прямую или на
нормальную ветвь стрелки, как задано в файле сигнализации, минус — на
другую). Ветвь, на которую стрелка переведена, соединена с её точкой, у
другой разрыв: это и есть контроль положения. У нормального положения свой
знак — короткая черта параллельно пути у стрелки вдоль плюсовой ветви; она
постоянная и при переводе не двигается («черточки нормального положения
стрелок статичны», движенец, 2026-12-14). Пока стрелка переводится, разрыв
у обеих ветвей (движенец: «Переводится — нет черты в обоих направлениях»),
как и у стрелки, потерявшей контроль; различает их знак у стрелки: при переводе больше ничего нет
(ни мигания, ни жёлтого квадратика: «При переводе разрывы в обе стороны! Не
нужен „мигает“ и жёлтый квадратик», движенец, 2026-12-14; разрывы заметные,
«Разрывы чуть побольше»), без контроля на её точке красный кружок, в нём красный «!», номер обычный
(«Только кружок», фото настоящего пульта МПЦ; «!» добавил тот же движенец,
2026-12-14; состояние 17). Стрелка, замкнутая ДСП
индивидуально (директивой «ИЗ»): положение рисуется как обычно (разрыв на
ветви, куда не переведена) и поверх точки стрелки красная рамка, номер
обычный, без замка (фото настоящего пульта МПЦ; «у заблокированных стрелок
директивой «ИЗ» их положение рисуется», тот же движенец, 2026-12-14; на
первых макетах рамка была пустой).
У номера своего знака нет: черту сверху или снизу, нарисованную на первых
макетах, убрали («черточки под цифрами зачем?», движенец, 2026-12-14). У
стрелки, замкнутой маршрутом, своего
знака нет: по ней идёт полоса маршрута. Стрелка с подвижным сердечником
крестовины (со своим приводом) подписывается «N/NС», как «11/11С» на фото
(С — «оборудован переводным сердечником крестовины»); необязательно, только
где это отмечено в файле сигнализации (`movable_frog` ставит автор: в
данных RTS такого признака нет, построитель его не угадывает). Номер стоит
у черты нормального положения, над ней или под ней, со стороны черты от
пути («номера стрелок у черты должен быть. Либо над ней, либо под ней, в
зависимости от схемы», движенец, 2026-12-14), и черта с номером стоит
прямо у стрелки («Номера стрелок с чертой нормального положения должны
быть прямо над ней (рядом)», тот же движенец); только где два номера,
смотрящие друг на друга через промежуток между путями, на мелком виде
налезли бы друг на друга (5 и 9, 6 и 10 на Берёзово), черта той, что
рисуется позже, сдвигается дальше по её ветви — это делает рисование, а
не данные; подсчёт подписей на этапе 1а проверяет, что каждый номер
касается своей черты. Взрезанная стрелка обозначается так же, как
потерявшая контроль, — красный кружок с «!» («Взрез имеет такое же
обозначение как и потеря контроля»); что из двух случилось, пишут
протокол и панель «Объект».

Светофоры (тот же движенец, 2026-12-14: «Розжиг настоящий»): у
микросветофора все линзы его светофора, сверху вниз, как на месте, нижняя —
у мачты; горящие линзы в своих цветах, мигающая — с кольцом, погашенные
тёмные с оттенком своего цвета, так что схема показывает показание, как его
видит машинист (два жёлтых — верхняя и нижняя жёлтые линзы, а не одна
точка). Мачта стоит у изостыка, головка смотрит по ходу его поездов, как на
привычных движенцам пультах, имя — за мачтой («поверни как было», тот же
движенец). Где головка дотянулась бы до стрелки, светофор сдвигают, а не
разворачивают («подвинь их»): на Берёзово выходные стоят на две клетки
дальше от горловин, а имена участков под головками входных — на ряд дальше
от пути. Построитель по маршруту (этап 1а) держит то же правило: головка
должна поместиться между изостыком и следующей стрелкой или подписью.
`SignalGlyph` несёт буквы линз (`SignalPoint::lenses`),
`LiveState` — биты горящих и мигающих (`SignalView::lit, flashing`); в
режиме RTS горят линзы, которые зажигает показание RTS. Панель объекта
«Огни на месте» остаётся, крупнее. Экраны так и нарисованы (2026-12-14).

Перегоны (тот же движенец): на пульте ДСП проходные светофоры не
отображаются; на каждом пути прилегающего перегона — только участки
приближения и удаления, по два (ближайшие к станции блок-участки: занят —
красный, свободен — серый, с направлением перегона); каждый рисуется
цепочкой маленьких стрелок по направлению движения, а не сплошной линией
(«Белые стрелки это участки приближения (серые свободны, красные
заняты)», фото настоящего пульта МПЦ): по стрелке на участок («Три
стрелки это участки приближения»), участки удаления так же, стрелками от
станции, без подписей («Не надо их подписывать»); НП (ЧП) — участок
станции от входного до первого изостыка («НП это участок от входного до
первого изостыка»), рисуется путём и входит в маршрут от этого светофора.
Масштаба здесь нет (2026-12-14, тот же движенец: «Участки приближения
ближе друг к другу. Участок от входного до первого изостыка удлини, а то
каша»): стрелки приближения и удаления стоят тесно, рядом со входным, а НП
(ЧП) рисуется такой длины, чтобы головка входного, его имя и имя участка
встали рядом, где бы ни был изостык на самом деле. Картинки экранов
так и нарисованы, без проходных (перерисованы 2026-12-13); виды автора
(редактор, топология) проходные оставляют. Весь перегон по блок-участкам остаётся видом ДНЦ (график
и круг этапа 9).

На двусторонней автоблокировке у каждого пути перегона на станции есть и
входной с неправильного пути («Почему тогда нет входных светофоров с
неправильных путей!?», движенец, 2026-12-14): НД и ЧД на Берёзово, рядом с
входным правильного пути (Н, Ч), слева по ходу своих поездов, у каждого
свой участок до первого изостыка (НДП, ЧДП). Работают так же, как входные
с правильного пути (движенец: «Входные с неправильных путей работают так
же, как и по правильному»): те же маршруты приёма на пути станции (НД →
IIП, 4П, 6П; ЧД → IП, 3П, 5П), те же команды (задание, отмена,
пригласительный, блокировка) и то же отображение; приём с неправильного
пути — после смены направления этого пути на станцию (ячейки ниже). В
данных это `Function::entry` с `wrong_track`, их находит вывод (шаг 6);
отчёт инфраструктуры перечисляет их с маршрутами (у каждого
`Route::wrong_track`); построитель рисует их на их стороне. Экраны их
показывают (2026-12-14).

На каждый путь прилегающего перегона (тот же движенец, 2026-12-11 и
2026-12-13), рядом с двумя участками, на пульте свои ячейки: лампа
контроля перегона (занят любой блок-участок — красная, все свободны —
серая), две лампы направления (стрелка установленного направления горит,
другая погашена: жёлтая, если станция на этом пути стоит на приём,
зелёная — если на отправление; обе мигают, пока смена ждёт согласия, как
подтвердил движенец), кнопка «Смена
направления» (у ДСП станции отправления) и кнопка «Дача согласия» (у ДСП
станции приёма, горит, пока смена её ждёт). Порядок одинаков на
однопутных и двухпутных перегонах и при обратном развороте: смена, затем
согласие, затем проходные встречного направления гаснут, а установленного
зажигаются (двусторонняя автоблокировка); отказ, пока путь занят или на
него задан маршрут. От «Дачи согласия» до переключения смена идёт 5–7 с
(тот же движенец, 2026-12-15: «5-7 секунд»): по умолчанию 6 с, своё время
перегона — в данных маршрута; лампы направления мигают до переключения
(«Мигают»). Вспомогательная смена нужна только при неисправностях
автоблокировки (тот же движенец): пока неисправностей АБ в модели нет, она
не делается (`ChangeDirection::auxiliary` остаётся false); подробности
движенец расскажет, когда дойдёт до неисправностей. На экране 01 ячейки
обоих перегонов нарисованы под схемой (2026-12-14).

## Тик на сервере

`GameServer::tick` делится на фазы (`net-protocol-v2.md`, «Владение
состоянием»):

1. **Ввод**: сетевые события, текст консоли, запросы автоматики →
   `World::submit` и ввод поездов.
2. **Поезда**: `step_own_trains` и поезда игроков (их протяжённости),
   ничего глобального не пишут; взрезы стрелок и «желаемые стрелки»
   становятся командами централизации.
3. **Инфраструктура**: `World::tick(dt × speed, extents, out)` с
   протяжённостями этого тика (его порядок выше: занятость, ход, команды,
   светофоры, выведенное, публикация). Игровое время, не реальное (сейчас
   шаг светофоров идёт по реальному `dt`).
4. **Вывод**: ответы, список изменений клиентам (v2), журнал, звонок.

В режиме RTS та же фаза гоняет вынесенную централизацию вокруг
`SignalSystem` RTS (он остаётся владельцем своих голов).

## Сеть

Типы сообщений протокола v2 48–79 (сделано 2026-12-18; в плане стояло
32–47, но 25–35 за это время заняли скриптовые моды).
`include/openrts/signalling/wire.hpp` называет их и пишет их тексты;
`include/openrts/net/v2/signalling.hpp` только несёт текст в поле 1
сообщения v2. Сторона, которая номера не знает, сообщение пропускает,
поэтому новой ревизии протокола не понадобилось. Тексты — канонический
JSON5 сессии в одну строку (тот же кодек, что у записей и хэша
состояния): около 0,4 кБ/с на пульт ДСП на учебной линии; двоичная форма
может заменить их за теми же номерами, если большая линия этого
потребует.

| Тип | Сообщение | Направление | Что |
|---|---|---|---|
| 48 | `sig_line` | s→c | файлы линии (её схемы), хэш инфраструктуры, номер и имя пользователя пульта, открыто ли ему меню тренажёра |
| 49 | `sig_people` | s→c | кто на линии и на каком месте |
| 50 | `sig_seated` | s→c | данное место (приветствие сессии: роль, станция или участки, правила, начало часов) или причина отказа |
| 51 | `sig_snapshot` | s→c | всё состояние |
| 52 | `sig_changes` | s→c | отсортированный список изменений тика (эпоха, `prev`, seq) |
| 53 | `sig_digest` | s→c | каждые 5 с: тик и хэш состояния |
| 54 | `sig_reply` | s→c | `Reply` с причинами и токеном подтверждения, под номером команды, который дал сам пульт |
| 55 | `sig_journal` | s→c | запись журнала (команды, ответственные, отказы, тревоги) |
| 56 | `sig_clock` | s→c | тик, скорость, пауза (шлётся при изменении) |
| 57 | `sig_preview` | s→c | кандидаты и что им мешает |
| 58 | `sig_graph` | s→c | событие графика движения (ГИД) |
| 59 | `sig_voice` | s→c | линии селектора, как их видит этот пульт (вызовы, кто говорит; без звука) |
| 60 | `sig_voice_note` | s→c | строка журнала селектора |
| 61 | `sig_document` | s→c | документ машинисту и его состояние |
| 62 | `sig_trainer` | s→c | включённые неисправности учебной линии, её поезда с вагонами и задания сценария (неисправности и задания сразу, поезда раз в секунду) |
| 63 | `sig_saved` | s→c | запрошенная запись или снимок |
| 64 | `sig_join` | c→s | «пришли мне линию» и уровень слов, которые пульт понимает (`level`) |
| 65 | `sig_seat` | c→s | запрос места (ДСП станции, ДНЦ нескольких участков) или уход с него |
| 66 | `sig_command` | c→s | `Command` (инициатора сервер заполняет по месту), с seq, который видел отправитель |
| 67 | `sig_preview_ask` | c→s | `SetRoute` для предпросмотра |
| 68 | `sig_resync` | c→s | «пришли мне снимок» |
| 69 | `sig_voice_action` | c→s | селектор: вызвать, ответить, сбросить, войти в канал, кнопка разговора |
| 70 | `sig_send_document` | c→s | документ машинисту |
| 71 | `sig_act` | c→s | действие тренажёра (неисправность, поезд, правила, бот) |
| 72 | `sig_set_clock` | c→s | время тренажёра: скорость, пауза, одиночные шаги |
| 73 | `sig_save` | c→s | запрос записи или снимка у сервера |
| 74 | `sig_trains` | s→c | линия настоящего маршрута: её поезда, чьи они и где; затем из чего состоит каждый (длина, масса, единицы, оси, локомотив: для карточки поезда) |
| 75 | `sig_train_number` | c→s | пульт ДНЦ: номер поезда |
| 76 | `sig_mark` | s→c | пометка графика движения: новая, изменённая или снятая |
| 77 | `sig_mark_ask` | c→s | поставить текстовую пометку (id 0) или снять пометку |

Пульт старой сборки пропускает незнакомые сообщения (здесь 76), сервер
старой сборки оставляет 77 со строкой в журнале.

**Уровень пульта.** Новое сообщение пульт, который его не знает,
пропускает; новое слово внутри знакомого сообщения — нет: текст
состояния у него не разбирается, и пульт без конца запрашивал бы
состояние заново. Поэтому в `sig_join` есть `level` — уровень слов,
которые пульт понимает (`console_level` в
`include/openrts/signalling/session.hpp`; `wire::join_text`), а пульт,
который ничего не сказал (сборки до правил 7 слали `{}`), считается
уровня 1. Уровень 1: первые девять показаний и причины до
`stretch_one_way`. Уровень 2 (правила 7): жёлтый мигающий, показания с
лунно-белым, причина `invitation_wrong_track`. Уровень 3 (правила 8):
причина `invitation_no_block`. Уровень 4 (правила 11): `source`
экземпляра маршрута — кто поставил маршрут, который ждёт в очереди;
слова состояния все уровня 4 (`state_level`), поэтому пульт уровня 2
или 3 получает состояние как есть, кроме этих слов: маршруты без их
источника. Пульту прежнего уровня
сервер пишет ближайшее из того, что этот пульт знает (`for_level`):
жёлтый и лунно-белый — как жёлтый, зелёный и лунно-белый — как зелёный,
два жёлтых и лунно-белый — как два жёлтых (верхний мигающий, где он
был), жёлтый мигающий — как зелёный, который там показывали правила
1–6; новую причину — как «здесь это невозможно». Снимок, изменения и
хеш в `sig_digest` считаются от этого же состояния, поэтому копия
прежнего пульта сходится с тем, с чем её сверяют, и он работает как
раньше, без новых показаний. Открытый светофор остаётся открытым, а
закрытый закрытым на любом уровне. Новое слово в сообщениях поднимает
`console_level` и получает свою строку в `for_level`. Сервер прежней
сборки текст `sig_join` не читает: пульт этой программы получает там
то, что есть у того сервера.

Ещё не сделано, номера 78–79 оставлены для них: интерес по районам
(сегодня пульт получает всю линию), уведомления машинистам и их
подтверждения. Правила ниже — из плана и называют их; то, что должно было
нести `sig_world` (хэш инфраструктуры), приходит в `sig_line`.

**Нумерация, разрывы и повторная синхронизация.**
- У каждого опубликованного тика есть `seq` (+1 на тик, 64-битный) в
  пределах эпохи `epoch` (случайное 64-битное число, выдаваемое при сборке
  мира: запуск сервера, перезагрузка файла сигнализации, новый маршрут).
  Хэш инфраструктуры идёт вместе с эпохой в `sig_world`.
- `sig_snapshot` несёт (epoch, seq) и всё состояние районов, которые он
  охватывает (весь интерес клиента или только что добавленные районы).
- `sig_changes` несёт (epoch, `prev`, seq) и изменения тиков после `prev`,
  отфильтрованные по интересу клиента. `prev` — seq последнего сообщения,
  которое сервер послал **этому клиенту** (снимок или изменения), так что
  тики, в которых для него ничего нет, пропускаются, не создавая разрыва.
- Клиент применяет сообщение, только если его эпоха — эпоха клиента и
  `prev` равен seq, который клиент применил последним. Иначе (разрыв,
  другая эпоха, сообщение, которое он не смог декодировать) он перестаёт
  применять, показывает «нет данных» на затронутых районах и шлёт
  `sig_resync`; сервер отвечает снимком на своём текущем seq; клиент
  отбрасывает все изменения с seq ≤ seq снимка. TCP сохраняет порядок, так
  что ничего не нужно буферизовать.
- `sig_digest` каждые 5 с: клиент так же хэширует свою копию каждого
  района (по возрастанию id, поля каждого объекта и `rev`); несовпадение —
  повторная синхронизация. Дайджест старше seq клиента игнорируется.
- Смена интереса: сервер шлёт снимок добавленных районов (с пометкой
  «частичный», той же эпохи и текущего seq) и перестаёт слать убранные.
- Новая эпоха: клиент заново выводит инфраструктуру (или отказывает, если
  хэш его файлов другой) и берёт полный снимок.
- Команды несут seq, который видел отправитель (`seen_seq`), только для
  журнала: проверяются они всегда на текущем состоянии сервера.

Клиент сам выводит инфраструктуру из тех же файлов (вывод детерминирован)
и сверяет хэш при входе; хэш другой — пульт отказывает с причиной и
предлагает файл сервера (позже). Интерес: ДСП — свои районы полностью,
ДНЦ — свой участок сводкой и открытую станцию полностью, машинист —
светофоры рядом с собой (сторона `SignallingView`).

## Сторона пользователя

Каждый экран, меню, диалог и состояние, нарисованные на синтетической
станции Берёзово и линии Сосновка — Берёзово — Липовая — Кедровая. Язык
интерфейса — русский; картинки показывают его. Правила для всех:
- смысл элемента управления — в его подписи или тексте состояния, никогда
  только во всплывающей подсказке; никакого текста за краем окна
  (переносится или прокручивается);
- всё, что меняет централизацию, — команда; её ответ (сделано, ждёт и
  почему, отказ и почему) виден у элемента и в журнале;
- ответственные команды подтверждаются дважды, с причиной и счётчиком;
- легенда всегда на экране; маневровые маршруты всегда выглядят иначе, чем
  поездные;
- один выбранный поезд для всех видов (схема, график, очередь, списки,
  камера 3D, окно машиниста).

Окна живут в библиотеке `dispatch/` (`openrts_dispatch`; редакторы — в
редакторе), как пристыковываемые окна ImGui, и их принимают две программы:
программа АРМ и игровой клиент («Отдельная программа»):

| Файл | Окно |
|---|---|
| `dispatch_client.hpp/.cpp` | зеркало состояния у пульта (из сообщений v2), выбранный поезд, команды наружу, ответы внутрь |
| `station_window.cpp` | АРМ ДСП: схема, панель команд, вкладки парков, панель объекта |
| `route_queue_window.cpp` | очередь карточками |
| `switches_window.cpp` | стрелки станции |
| `responsible_dialog.cpp` | подтверждение в два шага |
| `journal_window.cpp` | журнал с фильтрами |
| `line_window.cpp` | АРМ ДНЦ: линия |
| `train_graph_window.cpp` | ГИД |
| `train_card_window.cpp` | карточка поезда |
| `automation_window.cpp` | автодействие, поезда, поручённые автоматике (СНГ), или АВТО/РУЧН (Япония), её правила и предпросмотр |
| `why_window.cpp` | деревья «почему закрыт / почему ждёт / почему занята» |
| `inspector_window.cpp` | инспектор централизации (админ, автор) |
| `editor/src/signal_editor.cpp` | редактор светофоров |
| `editor/src/topology_editor.cpp` | секции, станции, парки, правки раскладки, маршруты, перегоны |
| `editor/src/signalling_check.cpp` | диагностика для автора |

### Отдельная программа (решено 2026-12-13)

АРМ — отдельная программа, `openrts-arm.exe`: диспетчеру не нужно
запускать игру, чтобы работать на пульте (тестеры: игра мешает, загрузка
вагонов и мира занимала больше, чем сама работа). Диспетчер, которому
нужен и 3D-мир, по-прежнему входит через игровой клиент как диспетчер, как
сейчас (`--mp-console`): те же окна, тот же вход на сервер, для сервера
ничего не меняется.

- **Что это.** Только интерфейс: без мира, земли, моделей, без симуляции
  поездов, без звука, кроме голоса и звуков пульта. Запускается за секунды
  и берёт мало памяти — рядом с игрой или на втором компьютере.
- **Рисует OpenGL, без WebGPU** (пользователь, 2026-12-13): тяжёлой графики
  в нём нет, поэтому он должен запускаться и на картошке. OpenGL 3.3 core,
  вплоть до 3.0 (собственный `imgui_impl_opengl3` ImGui, с GLFW); он
  никогда не линкует рендерер и не грузит `wgpu_native.dll`. Работает на
  старой встроенной графике, в удалённом рабочем столе и в виртуальной
  машине; в крайнем случае — программный `opengl32.dll` из Mesa рядом с
  ним. Для этого цель ImGui делится: `openrts_imgui` (ImGui и его сторона
  GLFW, без рендерера), `openrts_imgui_wgpu` (игра, окно сервера,
  редактор), `openrts_imgui_gl` (АРМ). `dispatch/`, `ui/` и `trackmap/`
  никогда не включают бэкенд рендерера: картинка, которую они показывают
  (значок), приходит как id текстуры ImGui от принимающей программы.
  Попутный выигрыш: у стороны OpenGL в ImGui есть multi-viewport, так что
  окна ОС в АРМ достаются даром.
- **Одна программа на все роли.** ДСП, ДНЦ (участок, ГИД, приказы) и
  инспектор администратора — одна программа, а не три: один вход, одно
  зеркало состояния, один выбранный поезд во всех видах, а ДНЦ часто нужно
  и окно станции (станция на диспетчерской централизации — его). Что
  открывается и что разрешено, решают роль и районы с сервера (ДСП — его
  станции и ГИД всего участка с возможностями ДНЦ, движенец из тестеров
  2026-12-13: «так же, как и для ДНЦ» (открытый вопрос 15); ДНЦ — его участок,
  график и окна его станций, команды там, где станция его; администратор —
  ещё и инспектор). У каждой роли своя раскладка («Раскладка ДСП»,
  «Раскладка ДНЦ»), хранится для каждого сервера.
- **Вкладка распорядителя («Распорядитель»).** Техническая часть
  сегодняшнего Track control, то, чего не делает ни настоящий ДСП, ни ДНЦ,
  уходит на свою вкладку в той же программе, отдельно от железнодорожной
  работы: поставить состав на карту, двигать, снимать с пути и удалять
  поезда, их номер, имя и заметки, владельцы (какой игрок ведёт), поезда
  трафика (ИИ), башмаки, пути следования; время игры, пауза и погода;
  сохранение и загрузка расстановок; игроки (сообщения, выгнать, впустить).
  Те же команды, что в окне сервера (`server.md`, «Окно»), поэтому на
  стороне сервера ничего нового.
  - *Кто её видит:* отдельное право от сервера. По умолчанию пароль
    диспетчера даёт оба, пульт и распорядителя, как сейчас: игровая
    условность, принята (пользователь, 2026-12-13); сервер может их
    разделить (мероприятие: поезда ставит организатор, ДСП только
    работают на станциях). Профессиональный вид прячет вкладку, если права
    у человека нет.
  - *Без установленного маршрута:* сервер присылает список составов (имя,
    вагоны, длина, роды) и пути следования; место выбирается на карте по
    линиям пути с сервера. 3D-предпросмотр состава — только при
    установленном содержимом маршрута.
  - *Игровой клиент её сохраняет* (та же библиотека); только 3D-вещи
    остаются за клиентом: камеры, телепорт, «перейти» в мире и Track
    control в одиночной игре.
- **Что в нём.** Окна `dispatch/`, и ничего больше:
  - сегодняшний пульт в режиме RTS (Track control с маршрутами станций,
    стрелками и светофорами; панель пульта с плашками и звонком
    приближения; игроки; чат, голос, вызов по радио), вынесенный из
    `viewer/src/` как есть;
  - с этапа 4 — родные окна (экраны 01–37); редакторы остаются в
    редакторе.
- **Вход.** Протокол v2 как пульт (`Role::console`) с паролем диспетчера,
  адресом сервера и ником, как `--mp-console`; форма запуска их помнит.
  Сервер только с протоколом RTS — отказ с причиной по-русски (АРМ нужен
  v2).
- **Участки ДНЦ** (предложение, 2026-12-18, ждёт пользователя; тестер
  спросил: «выбор участка ДНЦ — он будет один на всей карте или можно
  выбрать участок? У меня огромная карта с разными маршрутами, в один
  пульт ДНЦ не впихнуть»). `signalling.json5` маршрута перечисляет
  диспетчерские участки — сколько нужно его линиям: у каждого имя и
  станции по порядку, перегоны между ними — его; узловая станция
  принадлежит одному участку и граничит с другими. У каждого участка свой
  ДНЦ, свой вид участка и свой ГИД. После входа АРМ спрашивает роль и
  место: ДСП выбирает станцию (она становится его по директиве ДНЦ
  участка, лист 23, или сервера, если ДНЦ на участке нет); ДНЦ выбирает
  свободный участок из списка, на участок один ДНЦ; если людей мало, один
  ДНЦ берёт несколько (вид участка и ГИД — вкладкой на каждый). Админ
  сервера может дать или забрать участок. Районы ролей
  (`Actor::districts`) — станции взятых участков.
- **Маршрут ставить не нужно.** Всё, что рисуют пульты, приходит с
  сервера: станции, секции, маршруты и их состояние, раскладки схем
  (этап 4), а для Track control — линии пути (сообщение v2, раз при входе,
  сжатое; сеть путей у сервера есть). Если маршрут найден в местной
  установке, берётся он вместо линий, с проверкой того же хэша
  содержимого.
- **Игровой клиент это сохраняет.** `viewer` линкует `openrts_dispatch`;
  его режим пульта — тот же код, пристыкованный рядом с 3D-видом; игроку
  пульты не даются никогда (роли — у сервера).
- **Поставка** в том же zip; в лаунчере кнопка «АРМ ДСП / ДНЦ» рядом с
  «Играть».

**Линия на сервере (сделано 2026-12-18).** Первый сетевой шаг АРМ:
несколько человек за своими пультами на одной линии, которую держит
сервер.
- **Что держит сервер.** `openrts-server --signalling-line <файл>` (и
  сервер с окном) загружает файл линии библиотеки централизации и держит
  её для пультов, вошедших как диспетчеры
  (`server/src/signalling_host.cpp`). Сегодня это **учебная линия**: файл
  со схемами станций и своими поездами (например,
  `arm-demo/sim-line.json5`), а не путь маршрута, поэтому поезда игроков
  по ней не идут; станции самого маршрута появятся вместе с их выводом из
  базы пути (этапы 1, 1a, 3). Централизация, места и сессия — те, что
  останутся. Время линии стоит, пока на ней нет ни одного пульта.
- **Одна библиотека с обеих сторон.** Линия сервера — это `sim::Room`
  (`signalling/sim/room.hpp`): один тренажёр и для каждого севшего пульта
  тот же `LocalSession`, который АРМ держит для своего единственного
  человека; его сообщения уходят текстами (`signalling/wire.hpp`). Сторона
  пульта — `sim::RemoteLink` (`remote.hpp`): тот же `signalling::Session`,
  только с проводом посередине, так что окна `dispatch/` разницы не
  знают. Пульт собирает линию из файлов, которые прислал сервер, и
  сверяет хэш инфраструктуры; разрыв в изменениях или неверная сверка —
  повторный запрос снимка.
- **Места.** Один ДСП на станцию; один ДНЦ на диспетчерский участок, и
  один человек может держать несколько (в файле линии — `sections:
  [{name, stations}]`; без него вся линия — один участок). Место ДСП даёт
  окно станции и больше ничего: станция становится его игровым путём —
  «Запросить управление» и приказ ДНЦ участка (самого сервера, где ДНЦ
  никто не сидит). Бот-ДСП уходит со станции, когда туда садится человек;
  человек, который уходит, отдаёт свою станцию и станции своих участков
  автоматике. Запрос и распоряжение не переживают пульт, которого
  касаются: адресованное тому, кого уже нет на месте станции, снимается
  (распоряжение о возврате на диспетчерское управление, наоборот,
  исполняется), а запрос, на который в участке некому ответить (ДНЦ ушёл),
  получает распоряжение самого сервера; комната делает это обычными
  командами, поэтому запись их повторяет.
- **Полномочия по участкам.** Инициатор команды с места называет станции,
  за которые место отвечает (`Actor::districts`: у ДСП — его станция, у
  ДНЦ — станции его участков; заполняет сервер по месту, а не пульт), и
  централизация принимает команду ДСП или ДНЦ только для них. ДНЦ одного
  участка не даёт приказ за станцию другого, не отклоняет её запрос, не
  возвращает её на диспетчерское управление и не задаёт её маршруты при
  диспетчерском управлении: «станция … — другого диспетчерского участка».
  Один человек на двух участках может всё это в обоих. За какие станции
  отвечает ДНЦ — состояние самой станции (`StationState::dnc`, вместо
  одного флага на линию): запрос в участке без ДНЦ сразу получает
  распоряжение сервера, хотя в другом участке ДНЦ есть. Единственный
  диспетчер тренажёра, бот и запись, сделанная до участков, станций не
  называют и отвечают за всю линию; линия совсем без ДНЦ пишется в
  канонический текст по-прежнему, поэтому хэши таких записей те же. В
  окне участка у ДНЦ станции другого участка помечены «чужой участок»,
  открываются двойным щелчком, а их запросы — не его.
- **АРМ.** «Файл» › «Подключиться к серверу…» (адрес, имя, пароль
  диспетчера; адрес и имя запоминаются) или `openrts-arm --connect
  хост:порт --nick <имя> [--password …] [--seat
  <станция>|dnc|dnc:<участок>,<участок>]`. Вход —
  протокол v2 как пульт (`arm/src/server_link.cpp`); пока линия сервера
  не пришла, работает тренажёр самой программы. Затем «Место на линии»:
  станции и кто на каждой сидит, участки с галочками для ДНЦ, кто сейчас
  на линии; отказ называет, кто держит место. «Тренажёр» показывает
  неисправности и поезда сервера и управляет его временем, если сервер
  разрешает это пультам (`--signalling-no-trainer`: только сам сервер);
  запись или снимок пишет сервер, а файл сохраняется на компьютере
  пульта. При потере связи на экране остаётся последнее состояние и
  предлагается «Подключиться снова» (место запрашивается заново) или
  «Вернуться к тренажёру».
- **Селектор между людьми.** Вызов звонит на пульте другого человека, он
  отвечает или сбрасывает, канал ДНЦ показывает, кто в нём, кнопка
  разговора показывает, кто говорит, и слова передаются (сделано
  2026-12-18, «Голос селектора» ниже; если голос на сервере выключен —
  только вызовы); бот по-прежнему отвечает сам.
- **Консоль сервера.** `signalling` (кто где сидит, время, трафик),
  `signalling pause|go|speed <n>|restart`. В журнале сервера — строка о
  каждом пульте, который пришёл, сел, ушёл или получил отказ, и о каждом
  действии тренажёра с именем того, кто его сделал.
- **Проверено.** `openrts.signalling_net`: комната и пульты через
  поддельный провод, который теряет, повторяет, переставляет и портит
  сообщения; зеркала равны состоянию сервера; места и отказы; управление
  по приказу ДНЦ-человека и по приказу самого сервера; маршрут от своего
  ДСП и отказ чужому; смена направления, ждущая соседа-человека; вызовы
  между людьми; два участка, у каждого свой ДНЦ (приказ, отклонение
  запроса и команда диспетчерского управления за чужую станцию
  отклоняются; на запрос в участке без ДНЦ отвечает сервер), и один
  человек на обоих, которому можно в обоих; пульты, которые уходят с
  запросом или распоряжением в пути; тексты, которых пульт слать не
  должен (нечитаемые, вложенные без конца, имена, которых на линии нет,
  числа вне всякого диапазона, каждая команда, не называющая ничего):
  комната оставляет их или отклоняет словами и работает дальше; запись,
  запрошенная у сервера, проигрывается в то же состояние. Вживую:
  сервер на тестовом маршруте и пульты `openrts-arm --connect` (ДНЦ и два
  ДСП; на линии из двух участков — по ДНЦ на участок и два ДСП).
- **Режим пульта в игре** (18.12.2026). У игры, запущенной диспетчером
  (`--mp-console`, вход диспетчером из меню), на сервере с линией в
  маленьком окне «Централизация (АРМ ДСП / ДНЦ)» есть кнопка «АРМ ДСП /
  ДНЦ: открыть окно». Она открывает то же рабочее место, что и
  `openrts-arm --connect`, в одном окне игры, внутри которого стоят окна
  АРМ: место на линии, станция или участок ДНЦ, очередь, протокол,
  объект, селектор, «Тренажёр». Рабочее место — один код для обеих
  программ (`dispatch/workplace.hpp`, `dispatch::Workplace`); игра даёт
  ему своё уже открытое соединение (`viewer/src/arm_console.cpp` поверх
  `NetSession`: сообщения 48–79 для пульта сохраняются и передаются
  ему), так что второго входа нет, а к линии пульт присоединяется, когда
  окно открыто в первый раз. Свой пульт игры (карта, игроки, чат, голос)
  остаётся как был. Клавиши АРМ (F1–F9, Пробел, Esc) действуют, только
  пока клавиатура у одного из его окон; Esc уходит в меню игры, если
  АРМ нечего сбрасывать. Окна АРМ стыкуются с зажатым Shift, поэтому
  окна самой игры случайно не пристыкуются. Сервер без линии: окно так и
  пишет и называет параметр сервера, которым её включают.
- **Поток команд пульта** (`signalling/sim/room.hpp`). Комната берёт от
  одного пульта около 20 сообщений в секунду, 40 разом (вход, пересылка
  состояния и запрос записи стоят по десять; счёт идёт со скоростью
  линии, как и удержание пригласительного). Команда сверх предела
  получает отказ с причиной («слишком много команд подряд…»,
  `too_many_commands`), прочие сообщения сверх него оставляются;
  соединение не рвётся, другие пульты ничего не замечают. В журнале
  сервера — одна строка в начале и одна через несколько секунд, со
  счётом, а не строка на команду.
- **Проверено.** Тот же тест: пульт шлёт 1000 команд за тик — 40
  приняты, 960 отклонены словами, в журнале две строки, пульт остаётся
  на месте, оба зеркала равны состоянию сервера, команда другого пульта
  в это время принята, 15 команд в секунду в течение 10 с проходят
  целиком. Вживую: сервер с учебной линией, игра в режиме пульта и
  `openrts-arm --connect` на одной линии: маршрут, заданный в игре, виден
  в программе и наоборот, распоряжение ДНЦ из игры принято в программе.
- **Не сделано.** Перенос сегодняшнего пульта из `viewer/`; голос в
  селекторе; станции самого маршрута; расположение окон АРМ в игре не
  хранится между запусками (каждый раз обычное).

**В браузере (позже).** Тот же АРМ, собранный для веба (Emscripten,
WebGL 2 через тот же `imgui_impl_opengl3`): диспетчер на любом
компьютере — Mac, Linux, планшет, — ничего не устанавливая; страница
отдаётся статическими файлами (openrts.dev или сам сервер). Что для этого
нужно сверх настольного:
- **WebSocket:** у браузера нет TCP и UDP; кадры протокола v2 идут
  двоичными сообщениями WebSocket поверх TLS (`wss://`, раз страница
  HTTPS): сервер принимает их на своём порту, либо ретранслятор перед ним
  снимает TLS и передаёт дальше (VPS перед сервером сообщества);
- **голос** через звук и микрофон браузера (WebAudio, `getUserMedia`) —
  после текстового чата и звука вызова по радио;
- **нет окон ОС:** другой монитор — другое окно браузера со своим видом
  под тем же входом (сервер разрешает одному пользователю несколько сессий
  пульта);
- касания для планшета (базовый сенсорный ввод ImGui).

Закладывается сейчас, пока это дёшево: сетевая сессия пульта поверх
интерфейса транспорта (сейчас TCP, потом WebSocket); никаких вызовов Win32
в `dispatch/` (файлы, буфер обмена, звук — через `platform/` и `audio/`);
интерфейс никогда не ждёт поток (сеть в своём потоке на десктопе, цикл
событий браузера в вебе); настройки через одно хранилище (файл на
десктопе, локальное хранилище браузера в вебе). Сама веб-сборка — этап 4б,
когда встанет 4а и если диспетчеры попросят.

**Окна Windows.** Любое окно пульта вытаскивается из главного окна в
отдельное — настоящее окно Windows: свой заголовок («openRTS АРМ — ГИД
участка Сосновка — Кедровая»), своя кнопка на панели задач, развёрнуто или
на весь экран без рамки на своём мониторе (ДНЦ: график на одном мониторе,
участок на другом, станция на третьем; настоящие АРМ ДНЦ работают на двух —
четырёх). Затащенное обратно, оно снова пристыковывается. Закладывается в
архитектуру сразу: потом пришлось бы искать каждое место, которое считало,
что экран один:
- **multi-viewport ImGui** (ветка docking, `v1.91.9b-docking`, уже в
  сборке): окна ОС создаёт сторона GLFW; в АРМ их рисует сторона OpenGL,
  собственная ImGui. У стороны WebGPU игрового клиента в этой версии такого
  нет: окну пульта, вытащенному из игры, нужна наша — каждое окно ОС в свою
  поверхность и swap chain (`ui/src/viewports_wgpu.cpp`), позже и для АРМ
  не нужна;
- **окна — экземпляры, а не одиночки:** окно — это вид плюс ключ (станция,
  район, участок, окно времени), поэтому две станции или два графика
  открыты одновременно, при желании каждое в своём окне ОС;
- **ничто не считает экран единственным:** размеры и места — от окна, а не
  от дисплея; мышь — в координатах самого окна; меню, диалог или
  уведомление открываются над окном, которое их вызвало, на его мониторе;
- **раскладка** (какие окна, пристыкованы или вынесены, на каком мониторе,
  их ключи) хранится для роли и сервера; окно, чей монитор пропал,
  возвращается в главное окно;
- **рисуется только изменившееся:** окно ОС перерисовывается при смене
  состояния, при показанном им таймере или вводе, иначе ждёт; vsync каждого
  окна не должен заставлять окна ждать друг друга (показ — только
  нарисованного);
- **и в игровом клиенте:** диспетчер с 3D-миром выносит график на второй
  монитор; исключительный полноэкранный режим игры это выключает (без
  рамки — сохраняет).

### Эргономика (2026-12-13)

- **Масштаб интерфейса и размер шрифта.** Две настройки — «Масштаб
  интерфейса» (75–200 %) и «Размер шрифта», по умолчанию от масштаба
  Windows каждого монитора (монитор 4K рядом с 1080p: каждое окно — по
  своему). Отдельно от них Ctrl + колесо масштабирует саму схему или
  график. Для всего интерфейса openRTS, не только пультов (сейчас один
  шрифт 15 px). Как: ImGui 1.91 запекает шрифты в одном размере, поэтому
  смена пересобирает атлас и его текстуру, либо openRTS переходит на
  ImGui 1.92, где шрифты берут любой размер на каждом мониторе (решается на
  этапе 4а пробой обоих). Правило для каждого окна: размеры в единицах
  шрифта, никогда не фиксированные пиксели; каждый экран проверен при
  100 % и 150 % без текста за краем (перенос или прокрутка `ui/layout`).
- **График, схема и журнал на других мониторах:** «Окна Windows» выше;
  раскладки готовы для этого: «Один монитор», «Два монитора: схема | ГИД и
  журнал», «Три монитора: участок | ГИД | станция».
- **Подробности скрыты, пока их не попросят.** Экран ДСП по умолчанию:
  схема, панель команд, очередь, журнал. Деревья «почему», подробности
  панели объекта, история открываются кнопкой «Почему?» или щелчком и
  закрываются обратно; каждая панель сворачивается или закрывается (её
  место отходит схеме); у каждой подробной панели есть «Подробности:
  показать / скрыть». Идентификаторы, ревизии, тики и инспектор — только
  для администратора, автора или «для разработчиков». Раскладка
  «Компактный» оставляет только схему и панель команд.
- **Игровой и профессиональный режим — две разные вещи.**
  - *Правила* — у сервера, одни для всех диспетчеров на нём (честная
    игра): «Игровые» (стрелка 1 с, ручная очередь — убрана правилами 11,
    19.12.2026, — ответственная команда
    с подтверждением и причиной; по умолчанию) или «Профессиональные»
    (стрелка 3 с, спаренные 6 с; маршрут устанавливается как в жизни,
    около 40 с; ответственные команды в два шага со счётчиком и, по
    настройке, с разрешением ДНЦ). Открытые вопросы 1, 3 и 4 — это эти
    наборы.
  - *Вид* — у каждого свой: «Игровой вид» (подсказки на схеме:
    подсвечены возможные концы, что нажать дальше, отказ с «Показать
    мешающее», крупнее значки, легенда всегда на экране) или
    «Профессиональный вид» (как настоящий АРМ: без подсказок, плотно,
    только настоящие обозначения, команды и с клавиатуры: набрать «Н 3П» и
    Enter, как в командной строке ДСП).
- **Большие станции с десятками путей.** На картинках маленькое
  Берёзово; у Краснодара-1 десятки путей, поэтому:
  - вкладки парков и горловин (экран 10), вся станция — когда помещается;
  - подписи по масштабу: номера путей и литеры светофоров всегда, имена
    секций и номера стрелок — начиная с некоторого размера, мельче 13 px
    никогда (вместо этого скрыты; видны у выбранного объекта и в его
    панели);
  - построитель раскладки ставит подписи так, чтобы они не налезали, и
    считает те, что всё же налезают (этап 1а);
  - полоса обзора с рамкой видимой части, её можно тянуть;
  - поиск (Ctrl+F): светофор, путь, стрелка, секция или поезд по имени —
    по центру и мигает;
  - картинка пульта Краснодара-1, нарисованная до этапа 4 (экран 46),
    целиком и по паркам, чтобы проверить плотность.

![46](../images/signalling/46-dsp-big-station.png)
![47](../images/signalling/47-dsp-views.png)

### АРМ ДСП

![01](../images/signalling/01-dsp-main.png)
1. **Главный экран** (01): схема станции; панель команд (Поездной
   маршрут, Маневровый, Отмена, Пригласительный, Стрелки, Искусственное
   размыкание, Закрыть путь, Смена направления, Автодействие); вкладки
   станции, её парков и перегонов; панель объекта; очередь и журнал внизу;
   строка состояния (связь и пинг, роль и ник, кто управляет, игровое
   время). Проходные на перегонах убираются: показываются только участки
   приближения и удаления, а под схемой — ячейки каждого пути перегона;
   светофоры — микросветофоры со всеми линзами, среди них входные с
   неправильного пути (НД, ЧД) (выше).

![02](../images/signalling/02-dsp-route-start.png)
2. **Задание маршрута** (02): начальный светофор выбран; возможные концы
   подсвечены; путь под курсором показан заранее с положениями стрелок и
   скоростью; строка подсказки называет клавиши. АРМ на МПЦ подсказывает
   возможные концы пунктирной голубой рамкой у каждого светофора конца
   (движенец из тестеров, 2026-12-14); сам он считает подсказку ненужной и
   оставляет её на усмотрение разработчика, поэтому это настройка вида
   «Подсказывать концы маршрута»: включена в «Игровом виде», выключена в
   «Профессиональном» (решение пользователя, 2026-12-14), рисуется как на
   МПЦ. Как на МПЦ (движенец из
   тестеров): ЛКМ — начало, ЛКМ — конец (светофор конца маршрута: с Ч на
   I путь — до НI), затем подтверждение правой кнопкой в свободном месте
   или по светофору конца; команда уходит только после подтверждения, Esc
   сбрасывает выбор. Так же в обоих видах; в «Профессиональном виде»
   набранный маршрут подтверждает Enter. Строка подсказки становится «ЛКМ —
   начало, ЛКМ — конец, ПКМ — подтвердить; Esc — отмена» (на экранах 01–02
   старая). Любая команда идёт так же (движенец: «Любое действие требует
   подтверждения ПКМ»): директива на панели команд — левой кнопкой
   (поездной маршрут — по умолчанию, для него выбирать не надо, маневровый —
   через директиву «Маневровый», как подтвердил движенец),
   объект(ы) — левой, подтверждение — правой; Esc сбрасывает. Правая
   кнопка — только подтверждение («Правая кнопка только для
   подтверждения!!!», тот же движенец, 2026-12-14). Меню объекта
   открывается средней кнопкой (нажатым колесом) над светофором, стрелкой,
   путём или перегоном; пункт меню выбирает сразу директиву и объект,
   подтверждение — всё равно правой; те же действия есть на панели
   объекта. Ответственная команда после этого открывает своё окно (07).

   **Окно сообщений (протокол)**: каждый отказ, команда, ответ и событие
   станции — строка в нём, «дата и время» и «сообщение» (движенец: «Окно
   сообщений (протокол): дата и время. Сообщение»; «Отказы пишутся в окне
   сообщений»). Две колонки, без «кто»: сообщение не от этого ДСП и не от
   централизации называет автора в начале («ДНЦ: …»). У светофора ничего
   не всплывает. Фильтр и поиск над ним — добавка openRTS.

![03](../images/signalling/03-dsp-route-variant.png)
3. **Вариантный маршрут** (03): как на МПЦ (движенец из тестеров,
   2026-12-14): ЛКМ — начало, затем вариантная кнопка («В<n>», белая точка
   с именем на пути), если надо — несколько по порядку, затем конец, ПКМ —
   подтвердить; нажатые кнопки обведены, путь через них показан заранее.
   Построитель станции (этап 1а) ставит вариантную кнопку там, где начало и
   конец соединяют два пути: на куске, по которому идёт только другой путь,
   нумерация В1… в пределах станции; автор её двигает и переименовывает. На
   картинке пока старая точка «через» со списком вариантов; на Берёзово
   такой пары путей ещё нет, перерисованный экран добавит обходной съезд,
   чтобы её показать.

![04](../images/signalling/04-dsp-route-refused.png)
4. **Отказ** (04): строка в окне сообщений с причинами из словаря, у
   светофора ничего; панель светофора перечисляет причины с «поставить в
   очередь» и «показать, что мешает»; мешающие объекты обведены.

![05](../images/signalling/05-dsp-signal-menu.png)
5. **Меню светофора** (05), средней кнопкой: маршрут от него, маневровый маршрут, отмена,
   пригласительный (ответственная команда), открыть снова, заблокировать,
   почему закрыт, показать в 3D, свойства; недоступные пункты серые, с
   причиной.

![06](../images/signalling/06-dsp-section-menu.png)
6. **Меню секции** (06), средней кнопкой: искусственное размыкание
   (ответственная команда), закрыть путь, номер поезда, почему занята,
   свойства. Искусственная разделка, как на МПЦ (движенец, 2026-12-14):
   директива ИР, нужные секции маршрута (левой), ПКМ, окно ответственной,
   «Подтвердить», срабатывает счётчик; секции полосы мигают до окончания
   разделки. Пункт меню начинает то же самое с уже выбранной секцией.

![07](../images/signalling/07-dsp-responsible-confirm.png)
7. **Ответственная команда** (07): после ПКМ — отдельное окно (движенец:
   «Ответственная команда подтверждается в отдельном всплывающем окне
   после ввода директивы»): что произойдёт, причина, счётчик,
   «Подтвердить». Сервер проверил команду по ПКМ и держит подтверждение;
   если состояние с тех пор изменилось, окно просит подтвердить заново.

![08](../images/signalling/08-dsp-cancel-timer.png)
8. **Отмена при занятом участке приближения** (08): светофор начала
   перекрывается, полоса маршрута остаётся как была до конца выдержки
   (движенец: «При отмене маршрута полоса останется, светофор
   перекрывается с выдержкой времени»); оставшееся время — в панели
   маршрута и в карточке очереди «отменяется». Выдержка при занятом
   приближении: 3 мин для поездного, 1 мин для маневрового, как у сервера
   сейчас (подтвердил движенец, 2026-12-14).

![09](../images/signalling/09-dsp-invitation.png)
9. **Пригласительный** (09): красный и мигающий лунно-белый, пока ДСП
   держит ПКМ (сколько держит; таймера и продления нет), когда голова
   поезда дойдёт до светофора (держать до тех пор), ответственная запись
   в журнале; отпустил — гаснет сразу,
   как и при обрыве связи. Порядок (движенец, 2026-12-14): директива «ПС»,
   светофор начала, светофор конца, ПКМ, окно ответственной,
   «Подтвердить», затем держать ПКМ, пока голова поезда не пройдёт
   светофор. После «Подтвердить» маршрут встаёт жёлтой полосой, и
   пригласительный мигает, пока держат ПКМ (движенец); секция, занятая
   неисправной РЦ, в полосе остаётся красной.

![10](../images/signalling/10-dsp-park-view.png)
10. **Парк** (10): открыт один парк, остальные свёрнуты в заглушки с
    именами их распорядителей.

![11](../images/signalling/11-dsp-handover.png)
11. **Два распорядителя, передача** (11): чужой район притушен, с его
    распорядителем; передача горловины; владелец общей стрелки.

![12](../images/signalling/12-dsp-offline.png)
12. **Нет связи** (12): последнее известное состояние серым с «нет
    данных», команды выключены, переподключение.

**Звонки** (сделано 2026-12-18; тестеры: «АРМ молчит»). Программа
звонит тремя звонками (`dispatch/sounds.hpp`: когда звенит каждый и как
он звучит; `arm/src/sound.cpp`: звуковое устройство, через
`openrts_audio` — это miniaudio, без единой части отрисовки):

- *звонок приближения* своей станции ДСП: одна серия в полторы секунды
  на каждый поезд, в момент его вступления на участок приближения к
  входному (поезд направления сигнала). Пока поезд там, звонок больше
  не звенит (тестеры, 2026-12-18): для этого на пульте горит «Звонок
  приближения». У второго поезда на том же участке свой звонок; поезд,
  который уже был на участке, когда пульт сел на место, не звонит.
  Пульт ДНЦ и ДСП другой станции звонка не слышат. Электрический
  звонок с молоточком;
- *вызов соседа* по селектору: пока вызов звенит и на него не ответили.
  Телефонный звонок в две чашки, секунда звона и пауза;
- *вызов ДНЦ* одной станции: так же, пока звенит. Тональный вызов
  селектора, два тона дважды;
- *циркуляр ДНЦ* (его вызов всех ДСП сразу): три тона по возрастающей,
  каждый длиннее, чем у вызова, пока звенит. Пульту сообщается, что
  вызов — циркуляр (`VoiceChannel::circular`).

Все звуки программа синтезирует сама: записей в них нет. В меню «Вид» —
«Звук: включён / выключен» (состояние написано в самой строке) и под
ней «Громкость звонков: N %»; настройка хранится в папке пользователя
(`arm/sound.txt`). Тренажёр на паузе молчит. Без звукового устройства
пульт работает молча, и меню так и пишет; `--no-sound` отключает звук
на один запуск, а снимок звуковое устройство не открывает. Тест
`openrts.signalling_sound` держит, когда звенит каждый звонок, сами
звуки (петля начинается и кончается тишиной) и сведение их
проигрывателем без устройства.

**Голос селектора** (сделано 2026-12-18; движенец среди тестеров:
«туда же и селекторная связь»). На сервере, который передаёт голос,
слова по селектору идут готовым голосовым путём игры, не новым:
микрофон, Opus на 48 кГц кадрами по 20 мс (`audio/voice.hpp`), пакет
`openrts_voice` (`0x45DE`, net.md) по UDP, когда он есть у соединения,
выравнивание громкости у слушателя.

- *Кто кого слышит*, решает модель селектора, а не радио:
  `LocalSession::listeners()` (кнопка нажата в канале ДНЦ — все
  остальные в этом канале; нажата на поднятой линии соседа — человек на
  другом её конце; кнопка не нажата, вызов только звенит, ДСП вне
  канала — никто). Пульт помечает свои кадры как селекторные
  (`VoiceFrame::selector`, бит 4 флагов); сервер
  (`GameServer::relay_selector_voice`) спрашивает комнату пультов
  (`Room::hears`) и пересылает кадр только этим пультам: ни зоны радио,
  ни расстояния, игрокам — никогда. Последние слова разговора (пульт
  шлёт ещё 0,2 с после кнопки) доходят до тех, кто его слышал, в
  течение полусекунды. Разговор пульта по радио идёт как раньше.
- *Пульт* (`arm/src/sound.cpp`, `DeviceSound`): микрофон открывается
  при первом разговоре и читается, только пока нажата кнопка
  разговора; чужие разговоры играют через тот же микшер, что и звонки,
  не больше пяти сразу. Пока своя кнопка нажата, остальных не слышно
  (громкоговоритель селектора под педалью выключен; и нет воя от
  собственных колонок). Разговор, кадры которого перестали приходить,
  через полсекунды кончается сам.
- *«Вид»*, рядом со строками звука: «Громкость голосов селектора: N %»
  (от 0 до 200), «Микрофон: …» со списком найденных микрофонов и
  строкой «тот, что выбран в системе», «Громкость микрофона: N %» (от
  0 до 300), «Найти микрофоны заново». Хранится в `arm/sound.txt`.
- *Без микрофона* пульт слушает и не говорит, и пишет об этом в трёх
  местах: строка меню, заголовок селектора («голос: слушать можно,
  говорить нельзя») с плашкой и сами кнопки разговора («Говорить в
  канал: нет микрофона», выключены). С микрофоном окно показывает его
  уровень, пока кнопка нажата.
- *Где голос не передаётся*: голос на сервере выключен (`--no-voice`,
  `voice off`) — только вызовы, как раньше, и окно так и пишет;
  тренажёр — собеседник бот; пульт в окне игры — своего звука у него
  пока нет, его селектор пишет «на этом пульте голоса нет» (окно чата
  игры селекторные кадры как радио не играет). Запись голоса на сервере
  селектор не пишет (его пользователям о записи не сообщается); в
  журнале сервера — одна строка на разговор, без слов.
- *Проверено*: `openrts.signalling_net` (кто кого слышит через вызовы,
  канал, выход из него; отметка циркуляра), `openrts.server`
  (пересылка: только названным пультам, хвост после кнопки, ничего без
  комнаты, ничего от игрока, радио не тронуто),
  `openrts.signalling_sound` (разговор от микрофона одного пульта до
  микшера другого без устройств; тишина под своей кнопкой; конец
  разговора), `openrts.net` (бит кадра); и прогон сервера с тремя
  пультами openrts-arm, тон вместо микрофона (`sim.voice:tone:on`,
  `sim.voice:talk:<станция>|dnc`, `sim.voice:release:…` в сценарии).

### Очередь маршрутов

![13](../images/signalling/13-queue-panel.png)
13. **Очередь** (13): карточки во всех состояниях (задаётся, ждёт и
    почему, задан, отменяется, отказ, удержан), кто просил (ДСП, ДНЦ,
    автоматика, план), приоритет, удержание, отмена; фильтры. Очередь —
    добавка openRTS: на МПЦ движенца её нет («У меня накопления нет»,
    2026-12-14); она идёт с правилами «Игровые» (открытый вопрос 13).
    С правил 11 (19.12.2026) маршрут с пульта в очередь не встаёт
    никогда: в списке — заданные маршруты и те, с которыми ждут сервер,
    автоматика и автодействие, и кто поставил каждый.

![14](../images/signalling/14-queue-why.png)
14. **Почему ждёт** (14): условия маршрута деревом с ✓/✗ и оценкой.

![15](../images/signalling/15-queue-schedule.png)
15. **Поезда, поручённые автоматике** (15): при настройке сервера
    «разрешена» — карточки поездов, которые ДСП ей поручил, их времена,
    «Поднять», «Забрать у автоматики» (профиль СНГ).

### Стрелки

![16](../images/signalling/16-switch-menu.png)
16. **Меню стрелки** (16): перевести в + / −, заблокировать,
    вспомогательный перевод (ответственная команда), местное управление,
    показать в 3D, почему не переводится.

![17](../images/signalling/17-switch-states.png)
17. **Состояния стрелки** (17): плюс, минус, переводится (разрыв у обеих
    ветвей и больше ничего; черта нормального положения на месте), потеря контроля, замкнута маршрутом,
    заблокирована, занята, местное управление, взрезана; это легенда:
    короткое название и один признак, без абзацев пояснений (движенец,
    2026-12-14: «просто стрелка прямо»). Руководство по пульту — когда он
    будет в игре. В макетах пояснения остаются; на пульте в игре — только
    основная информация, легенда и пояснения — в отдельном окне (Справка ›
    Условные обозначения), не на экране пульта (тот же движенец,
    2026-12-14).

![18](../images/signalling/18-switch-table.png)
18. **Стрелки станции** (18): таблица, фильтр проблемных, групповые
    команды.

![19](../images/signalling/19-switch-aux.png)
19. **Вспомогательный перевод** (19): под занятой секцией; ответственная
    команда.

### АРМ ДНЦ

![20](../images/signalling/20-dnc-line.png)
20. **Линия** (20): станции прямоугольниками с их управлением (ДЦ, ДСП
    на автономном, пустая — по умолчанию никто) и режимом, перегоны с
    блок-участками и направлением, поезда с опозданиями, тревоги.

![21](../images/signalling/21-dnc-station-open.png)
21. **Открытая станция** (21): схема на диспетчерском управлении:
    «Передать ДСП…», «Местное управление…», автодействие по главному пути;
    маршруты задаёт ДНЦ, автоматики на станции в ДЦ нет.

![22](../images/signalling/22-dnc-direction.png)
22. **Смена направления перегона** (22): её условия, согласие соседа,
    обычная или вспомогательная (вспомогательная — только при
    неисправностях АБ, до них не делается).

![23](../images/signalling/23-dnc-control-request.png)
23. **Запрос управления** (23): ДСП просит станцию, пустую или на ДЦ:
    она переходит к нему на автономное управление только директивой ДНЦ, и
    обратно в ДЦ так же; сам ДСП станцию не забирает (движенец из
    тестеров, 2026-12-15: «Передача ДСП и прием только с соответствующей
    директивы ДНЦ. Сам не может»). В жизни ДСП просит по телефону или
    радио; в игре, как предложил тот же движенец (2026-12-15: «Давай
    сделаем кнопку», «Давай сделаем так»): на АРМ ДСП кнопка «Запрос
    управления», запрос виден на экране ДНЦ, ДНЦ даёт директиву, и
    станция переходит, только когда ДСП нажмёт у себя «Принять» (лист 23:
    у ДНЦ «Дать директиву», «Отказать…», «Позже», и что потом видит ДСП:
    директиву с «Принять» и «Отказаться…»; пока он не принял, станция
    пустая). Если ДНЦ
    на сервере нет, запрос удовлетворяет сам сервер, с записью в журнал
    **(по умолчанию)**. При «только пустые станции» автоматика со станции
    уходит.

![24](../images/signalling/24-dnc-order.png)
24. **Приказ машинисту** (24): шаблон, текст, отправлен, доставлен, принят.

**Селектор** (листы 52, 53). Движенец из тестеров (2026-12-18): «в
пульте ДСП/ДНЦ должна быть предусмотрена селекторная связь с соседними
ДСП и с ДНЦ. Выглядеть должно как отдельное окно. У ДНЦ должны быть все
его станции с ДСП». Отдельное окно «Селектор» в обоих пультах, выносится
наружу, как любое:
- у ДСП: строка на каждую соседнюю станцию по его перегонам (её ДСП по
  имени, или «ДЦ — ДНЦ», или «пустая: никто») с кнопкой вызова и канал
  ДНЦ с кнопками «В канал ДНЦ» / «Выйти из канала»;
- у ДНЦ: все станции его участка, у каждой — кто её держит (ДСП, ДЦ,
  пустая) и в канале ли её ДСП, кнопка вызова на строку, «Циркуляр» —
  вызвать всех, и одна кнопка разговора — в свой канал.

Как идёт разговор — ответы движенца (2026-12-18): «ДСП вызывает, у соседа
звонок. Говорить можно только когда ответит. ДНЦ может говорить как с
отдельной станцией, так и со всеми. ДСП подключается к каналу ДНЦ нажатием
кнопки и попадает в канал связи ДНЦ. Говорить только при нажатой кнопке.
Если подключились к каналу, то могут просто слушать.» Значит:
- вызов ДСП соседу звонит у того (звук и мигающая строка), говорить
  можно только после ответа; пока один из них не положит трубку, линия
  только их;
- канал ДНЦ — одна линия: ДСП входит в неё кнопкой «В канал ДНЦ» и дальше
  слышит всё, что в ней говорят, — слова ДНЦ всем и ответы других
  станций; выходит той же кнопкой; в окне ДНЦ видно, кто в канале;
- у ДНЦ одна кнопка разговора, он всегда говорит в свой один канал, его
  слышат все ДСП в нём (движенец: «Разговор слышно тем ДСП, кто подключен
  к каналу ДНЦ»; «У ДНЦ для разговора только одна кнопка. Он говорит в
  один свой канал. Кнопки вызова ДСП отдельно для каждой станции»);
  кнопка вызова на каждую станцию звонит у её ДСП, «Циркуляр» — сразу у
  всех ДСП участка («Добавьте кнопку «циркуляр» — это вызвать всех ДСП»);
  ответив, ДСП в канал сам не попадает, он нажимает «В канал ДНЦ»
  («Должен нажать»); разговор двух соседей — только их;
- любой разговор — с нажатой кнопкой, как вызов по радио;
- в журнале — кто кого вызвал, кто вошёл в канал и вышел, когда и сколько
  говорили (сами слова не записываются).

![52](../images/signalling/52-dsp-selector.png)
52. **Селектор ДСП** (52): канал ДНЦ (кто в нём, кто говорит, «Говорить в
    канал — держите», «Выйти из канала»); соседние станции по перегонам с
    тем, кто их держит, вызывает Липовая («Ответить», «Сбросить»); журнал
    селектора.

![53](../images/signalling/53-dnc-selector.png)
53. **Селектор ДНЦ** (53): его канал (в нём 2 из 3 ДСП, кто не в нём),
    одна кнопка «Говорить в канал — держите» и «Циркуляр — вызвать всех
    ДСП»; все станции участка — кто держит и
    в канале ли, вызов Кедровой звонит («Отменить вызов»); журнал. Идёт по нынешнему голосу (`openrts_voice`,
Opus, сервер передаёт) отдельным каналом, не поездной радиосвязью («Голос
селектора» выше, сделано 2026-12-18); если голос на сервере выключен,
окно так и пишет, и вызовы только звенят. Окно пришло с этапом 4a. В тренажёре АРМ вызов станции бота даёт строку «тренажёр: собеседник —
бот».

**Пожелания к селектору** (тестеры, 2026-12-18; позже, пока не в плане
работ): звуки как на настоящем селекторе — тональные сигналы циркуляра и
свой звук перед вызовом станции, нарезанные из записей самих тестеров (в
игру — только с их согласия и только файлами, которые они пришлют; до
тех пор вызовы и циркуляр — синтезированные тоны); и
модель телефона в свободном месте пульта справа: поднять трубку, чтобы
ответить или позвонить.

**Бланки** (листа пока нет, позже). Тот же движенец (2026-12-18):
«предусмотреть в дальнейшем отдельную вкладку либо окно с бланками
документов. Учесть возможность их заполнения ДСП/ДНЦ и необходимость их
прямой передачи машинисту всплывающим окном». Тестеры назвали бланки
ДУ-46, ДУ-52, ДУ-54, ДУ-55, ДУ-56 и книгу ДУ-58; у движенца они все есть,
он предложил их прислать. Сначала — его ответ (2026-12-18): «Нужнее бланк
предупреждения формы ДУ-61 и путевая записка формы ДУ-50. Достаточно
прочитать и подтвердить кнопкой о восприятии.» Значит, первыми — ДУ-61 и
ДУ-50, а машинист бланк только читает и подтверждает одной кнопкой, в
ответ ничего не заполняет. Вкладка «Бланки» в обоих пультах: выбрать бланк,
заполнить поля (станция, поезд, путь или светофор, время, причина; номер
бланка — из журнала; имя ДСП или ДНЦ — подпись), обязательные
проверяются до отправки; отправленный поезду, он открывается у его
машиниста всплывающим окном в кабине, бланк как на бумаге, пока тот не
подтвердит одной кнопкой, что прочитал; пульт видит «отправлен, доставлен,
подтверждён», как приказы
листа 24, журнал хранит бланк целиком. Бланк — отдельный документ (RML и
RCSS RmlUi, выбор пользователя для окон от сервера, 2026-12-05; RmlUi
рисует и через OpenGL 3, так что подходит АРМ), его поля — данные, так что
набор растёт без кода. Какие бланки после этих двух и кто какой выдаёт —
решают ответы движенца; рисовать до его фото ДУ-61 и ДУ-50 не будем.

### ГИД, график движения

![25](../images/signalling/25-gid-main.png)
25. **График** (25): план тонкой линией, факт толстой, прогноз пунктиром,
    текущее время; станция, раскрытая по путям; выбранный поезд на всех
    видах. План бесцветный, факт (и его прогноз) цветной по поезду:
    пассажирские и пригородные красным, грузовые по типу (транзитные,
    сборные, вывозные, участковые), движенец из тестеров 2026-12-13; цвет
    и толщину каждого рода по пунктам таблицы нумерации он дал 2026-12-15
    («Номера поездов» ниже; листы 25–29 перерисованы по нему в тот же
    день: сквозные 24xx голубые, пригородные 68xx красные, сборный 3402
    голубым пунктиром, локомотив 4401 синим пунктиром).
    Прогноз пунктиром, цвет по типу поезда (движенец: «Прогноз пунктиром, а
    цвет в соответствии с типом поезда»).

    Знаки на графике, как движенец из тестеров описал настоящий ГИД
    (2026-12-15, с фото экрана):
    - стоянка — горизонтальный отрезок нитки по её пути раскрытой станции;
      номер пути у нитки не пишется (путь виден по сетке раскрытой
      станции);
    - минуты опоздания или нагона на нитке не пишутся: они только в
      карточке поезда (29) и в карточке расписания;
    - сетка времени — засечки на оси каждой станции (движенец: «Линии
      должны быть не сплошными, а засечками на осях станций»): точка
      каждую минуту, короткая засечка каждые 5 минут, длинная — каждые
      полчаса; сплошные линии через весь график — только часы, с цифрой
      сверху (его второе фото);
    - номер поезда пишется вдоль его нитки, под её наклоном, а не
      горизонтальной плашкой (движенец: «Номера поездов должны быть
      параллельно их ниткам»);
    - «окно» на перегоне — пунктирный параллелограмм на его время; стороны
      наклонены влево — нечётный путь перегона, вправо — чётный (его слова
      «угол влево» и «угол вправо»), то есть нечётный — «\», чётный — «/»,
      он сверил по листу 25 (2026-12-15); на раскрытой станции —
      прямоугольник по пути или путям, где идут работы, на свёрнутой —
      горизонтальная полоса по её оси, жёлто-белые, как на фото (движенец,
      2026-12-16: «Обозначение окна на раскрытой станции должно быть
      прямоугольником по тому пути или нескольким путям, где производятся
      работы. На нераскрытых — как у тебя»); на листе 25 есть оба: путь 6
      Берёзово, её пути 3 и 5 вместе, путь свёрнутой Сосновки;
    - метки путей у окон и треугольнички у станций с фото не рисуем:
      движенец — «Метки и треугольники нам с тобой не нужны»;
    - график двигается вверх-вниз и влево-вправо (движенец, 2026-12-16:
      «Участок должен двигаться вверх/вниз и влево/вправо»): колесо
      прокручивает станции, Shift+колесо — время, Ctrl+колесо меняет
      высоту; полосы прокрутки справа (где мы на участке) и под графиком
      (где мы в сутках); линейка времени и «сейчас» остаются сверху (листы
      25 и 51);
    - весь участок помещается по высоте: «Высота: все станции по окну» —
      по умолчанию, 15 станций, раскрытые тоже, на одном экране 1920×1080
      без прокрутки (движенец, 2026-12-16: «если у диспетчера будет 15
      станций, они должны помещаться»; лист 50); свёрнутая станция
      занимает одну строку, имя и кто задаёт маршруты — рядом;
    - правило для многих станций (тестеры, 2026-12-20, 27 станций
      Успенска: «сжат лист, справа блок-участки слились в кашу»): линии
      двух станций никогда не ближе 18 пикселей (строка шрифта имён и
      немного места), на любой высоте. Участок, которому при таком
      промежутке нужно больше окна, не сжимается: он прокручивается и «по
      окну» (колесом и полосой справа), а над именами график пишет,
      сколько видно, «Видно станций: 21 из 27; прокрутка колесом»;
    - мини-схема линии справа от графика стоит на собственных строках
      графика: табличка каждой станции — на её линии, прокручивается
      вместе с ней, при любой высоте (колесо над ней прокручивает
      график). Между двумя табличками блок-участки перегона рисуются,
      сколько позволяет место: каждый со стыками и стрелками направлений;
      при меньшем месте — два пути и число блок-участков между ними; при
      ещё меньшем — одни пути; иначе ничего. Заголовок над табличками
      называет пути (II вверх, I вниз) и говорит, когда блок-участки
      нарисованы проще или скрыты («Где мало места, блок-участки скрыты»;
      ×2 и больше их показывает). Поезд на перегоне, где его номеру нет
      места, стоит за табличками с линией-выноской к своему пути; номера
      поездов не ложатся ни друг на друга, ни на таблички. Слишком длинное
      для таблички имя обрезается «…»; щелчок по табличке выводит станцию
      в панель «Объект»: полное имя, километр, кто задаёт маршруты,
      блок-участки до соседей (`graph.select:station:<имя>`). Проверки:
      `tests/dispatch_graph_layout_test.cpp`.

    **Пометки на графике** (сделано 2026-12-18; `signalling::GraphMark` в
    `session.hpp`, `signalling/sim/graph_watch.cpp`, окна — в
    `dispatch/src/line_desk.cpp`). Три вида:
    - **слова диспетчера.** «Правка мышью» в строке инструментов
      переключает мышь на них: щелчок по графику (по линии станции, по
      месту на перегоне, по нитке поезда) спрашивает текст в маленьком
      окне, где точка названа словами («08:14 · Берёзово — Липовая · поезд
      2402»); те же слова идут за указателем мыши. Пометка — булавка в
      точке и текст в рамке. Ставят и ДСП, и ДНЦ. Сервер хранит пометку,
      и её показывает каждый пульт линии, пришедший позже — тоже; щелчок
      по ней открывает карточку: текст, кто написал («ДСП Берёзово
      (Иванов)», «ДНЦ», «вы») и когда, и «Снять пометку» — автору и ДНЦ
      (сервер проверяет то же: другому ДСП отказ строкой в его
      сообщениях). 200 знаков текста, одна строка; не больше 500 текстовых
      пометок на линии;
    - **поезд у закрытого входного**, ставится сама: поезд десять секунд
      стоит на участке перед входным светофором, который горит красным.
      Красная полоса над ниткой идёт от момента остановки до открытия
      сигнала или до ухода головы поезда с этого участка («у Н · 5 мин»;
      пока поезд ждёт, полоса тянется до «сейчас»; поезд, который
      подтянулся к сигналу и снова встал, ждёт дальше — пометка одна). Её никто не ставит руками, а
      снять может только ДНЦ;
    - **время хода больше нормы**, ставится сама: время между событиями
      поезда на двух соседних станциях (проследование или отправление
      там, проследование или прибытие здесь) сравнивается с нормой
      перегона для рода поезда и направления; начиная с целой минуты
      сверх нормы у прибытия встаёт жёлтое «+3 мин», а карточка говорит
      «перегон Берёзово — Липовая: 11 мин при норме 8 мин». Нормы —
      данные линии, `running` у перегона в файле линии
      (`sim::Line::running`): `running: {passenger: 300, freight: [420,
      450], suburban: {run: 330, start: 60, stop: 30}}` — секунды от оси
      одной станции до оси следующей, в обе стороны или отдельно нечётное
      и чётное, с добавкой на разгон после стоянки и на замедление перед
      ней. **Где линия не даёт нормы для рода поезда, такой пометки нет**:
      ничего не выдумывается. У учебной линии нормы свои (сколько её
      поезда идут на своих скоростях без помех, с округлением вверх до
      минуты); у линии настоящего маршрута их пока нет, там ставятся
      только первые два вида. Плановая нитка поезда как источник нормы
      ждёт плана на графике.
    Пометки не входят в состояние централизации: запись проигрывается
    без них, а две автоматические появляются снова по ходу проигрывания;
    слов диспетчеров нет ни в записи, ни в снимке (они живут, пока живёт
    линия на сервере). В легенде — три новых знака.

    **Поздно пришедшие пульты.** Сервер хранит, что делали поезда (до
    60 000 событий), и стоящие пометки: пульт, занявший место позже или
    заново после обрыва, получает их и рисует тот же график, что и
    остальные.

    **Карточка поезда** (тестеры, 2026-12-18: «почему при наведении на
    ГИД не показывает данные о поезде — длина, вес»). Указатель над
    ниткой или над номером поезда показывает рядом карточку поезда;
    щелчок выбирает поезд, и та же карточка стоит в панели «Объект», где
    она остаётся (`dispatch::train_card`, `dispatch/src/train_card.cpp`:
    одна карточка на оба места). Её строки: вид и направление, длина в
    метрах и в условных вагонах (по 14 м, с округлением вверх), масса в
    тоннах, единицы в составе (и сколько из них локомотивов), оси,
    название ведущего локомотива, как оно записано в его файле, кто
    ведёт (имя игрока, сервер, никто, тренажёр), что поезд делает сейчас
    и с какой скоростью, где он. Строка есть только тогда, когда её
    значение известно: у учебного поезда есть длина и нет массы, осей и
    локомотива (сценарий их не задаёт), и за него ничего не
    придумывается; опоздание против плана — в блоке
    «Расписание» ниже. Нитка поезда, ушедшего с
    линии, говорит только, чем он был. Цифры поездов настоящей линии —
    собственные данные игры: сервер кладёт длину, массу, единицы, оси
    (считаются так же, как их считают тормоза) и локомотив после девяти
    значений каждой строки сообщения 74; тренажёр кладёт `length` в
    каждый поезд сообщения 62. Пульт прежней сборки читает знакомые
    значения и остальное оставляет; новый пульт на прежнем сервере
    показывает карточку без этих строк. Сценарий:
    `graph.select:train:<номер>`, `graph.hover:<номер>` (карточка, как
    если бы указатель стоял на нитке, — для снимка).

    **Окно карточки** (тестеры 2026-12-22, по фото карточки настоящего
    ГИД: «по ЛКМ открывается карточка», при наведении — ничего). Щелчок по
    нитке или номеру поезда открывает его карточку в отдельном окне
    (`dispatch::train_sheet`, `GraphDesk::draw_sheet`); указатель над
    ниткой показывает только руку, указатель сценария (`graph.hover`) —
    по-прежнему малую карточку. Шапка как у настоящей: номер, признаки,
    индекс; последняя операция (прибытие, отправление, проследование) со
    станцией, временем и путём — красным; время её по нормативному
    графику и отклонение, источник (первая станция плана → где поезд →
    последняя станция плана) — зелёным; масса, длина в условных вагонах и
    метрах, вагоны без локомотивов, пассажирские, оси, тонн на ось;
    локомотив, единицы с тягой, машинист, скорость, путь перегона.
    Вкладки: «Расписание» (блок выше, с прокруткой вбок), «Локомотив»,
    «Назначение вагонов», «Натурный лист», «Груз». Чего сервер не
    передаёт — «—»: признаки, индекс, парк, головной и хвостовой вагоны,
    назначение вагонов, груз и список по вагонам (строки сообщения 74
    несут только итоги поезда). Сценарий: `graph.card:<номер>`.

    **Блок «Расписание» в карточке** (19.12.2026; столбцы — движенцев
    среди тестеров, в их порядке и с их заголовками;
    `signalling/schedule.hpp`, `schedule_rows`;
    `dispatch::train_schedule`, `draw_train_schedule`). Под строками
    карточки, и у указателя, и в панели «Объект», стоит таблица: строка
    на каждую станцию, где поезд был или где он запланирован, и девять
    столбцов: «Станция»; «Путь и парк» (номер пути; парков в линиях пока
    нет, писать нечего); «Время прибытия»; «Отклонение от расписания по
    прибытию»; «Время отправления или проследование сходу»
    (проследование без остановки — время с пометкой «сходу»);
    «Отклонение от расписания по отправлению или проследованию»;
    «Нормативный график — прибытие»; «Нормативный график —
    отправление»; «Примечание». Фактические времена — события графика
    (прибыл, отправился, проследовал станцию), с точностью до минуты.
    Отклонение — в целых минутах со знаком, «+» опоздание и «−» раньше:
    разность минут двух времён, как их показывает таблица. У поезда,
    который остановился там, где по плану проследование (перед закрытым
    выходным), строка одна, с прибытием, и это прибытие сравнивается с
    плановым проследованием. Примечание — пометки графика этого поезда
    по этой станции: стоянка у закрытого входного, время хода по
    перегону сверх нормы при прибытии, текстовая пометка диспетчера на
    станции. Таблица широкая: заголовки переносятся внутри своих
    столбцов, а там, где места меньше девяти столбцов (панель
    «Объект»), она прокручивается вбок; у указателя она занимает не
    больше ширины окна. У маневрового состава такого блока нет.
    Нормативный график есть там, где он есть у линии. Учебная линия: он
    считается для каждого поезда сценария или окна «Тренажёр»
    (`sim::planned_times`) из момента появления поезда, перегонных
    времён хода его рода (`running` в файле линии, с добавками на разгон
    и замедление) и времён его стоянок; от конца линии до первой станции
    поезд считается идущим так, как ходят поезда тренажёра. Он кончается
    там, где у перегона нет времени хода для этого рода. Тренажёр хранит
    планы, которые ему дали (`Simulator::plans`, в состояние не входят);
    пульт тренажёра на сервере берёт их из сценария в файле линии. У
    настоящего маршрута расписания поездов пока нет, поэтому два столбца
    и отклонения там пустые, а строки — станции, где поезд уже был:
    расписание собственных поездов сервера — следующее, что нужно
    передавать (в строках поезда сообщения 74 для него места нет).
    Проверки: `test_schedule` в `tests/signalling_graph_test.cpp`.

![50](../images/signalling/50-gid-15-stations.png)
50. **Участок из 15 станций** (50): все 15 по высоте окна, Липовая и Дубки
    раскрыты по путям, 10:00–14:00; полоса прокрутки времени под
    графиком.

![51](../images/signalling/51-gid-scroll.png)
51. **Прокрутка участка** (51): высота ×2, видны Рябиновая — Вязовка,
    полоса справа — где мы на участке; линейка времени и «сейчас» стоят на
    месте.

![26](../images/signalling/26-gid-edit-order.png)
26. **Изменение порядка** (26): линия одного поезда перетащена перед линией
    другого; результат показан до «применить».

![27](../images/signalling/27-gid-edit-track.png)
27. **Изменение пути приёма** (27): остановка перетащена на другой путь.

![28](../images/signalling/28-gid-conflict.png)
28. **Прогнозируемый конфликт** (28): тревога на линиях, два предложения,
    принять или отклонить.

![29](../images/signalling/29-gid-train-card.png)
29. **Карточка поезда** (29): план и факт по станциям, состав, машинист,
    маршрут, действия, источник каждой отметки факта («автомат» /
    «вручную»). Открывается одинарным кликом по нитке, поезд при
    этом выбирается (движенец из тестеров: «Клик должен быть одинарным»);
    перетаскивание — правка (26, 27). Поля — по карточке поезда настоящего
    ГИД, присланной движенцем (2026-12-13), поля, а не вид: последняя
    операция с однобуквенным кодом рядом с названием (П — прибытие, О —
    отправление, С — проследование, как там; движенец), её время, путь и
    парк, её источник (СЦБ, то есть автомат,
    или вручную) и станции, между которыми она снята; время по
    нормативному графику и отклонение (+0:02); масса, длина в условных
    вагонах с локомотивом и без, оси (52 × 4) и тонн на ось; номера
    головного и хвостового вагонов; вагоны по видам и особые (негабарит,
    опасные грузы, живность); серия и номер локомотива; явка бригады и
    время работы (у игрока — с того, как принял поезд); путь перегона, по
    которому поезд отправляется; индекс поезда (станция формирования,
    номер, назначение), если у станций есть коды ЕСР.

### Номера поездов (профиль СНГ)

Движенец из тестеров прислал таблицу нумерации, по которой работает ГИД
(2026-12-15, три фото таблицы РЖД): номер поезда говорит, какого он рода.
Профиль СНГ хранит её данными. ГИД красит поезд по роду, который даёт его
номер (пассажирские и пригородные красным, грузовые по роду, 25); карточка
поезда показывает род (29); сервер предупреждает (но не запрещает), если
номер, данный поезду, вне диапазонов его рода; генератор движения берёт
номера из нужного диапазона. Номера на листах в неё укладываются: 2403,
2406 и 2408 — сквозные, 6812 и 6814 — пригородные.

Цвета ниток по пунктам таблицы (движенец, 2026-12-15). Прогноз
пунктирного рода тоже пунктирный: его отличают цвет и место за линией
текущего времени.

| пункты | поезда | нитка |
|---|---|---|
| 1.1, 1.2 | пассажирские, пригородные | красная |
| 1.3 | технические | жёлтая |
| 1.4 | специализированные грузовые | коричневая жирная |
| 1.5.1–1.5.3 | соединённые, порожние 350–520 осей, тяжеловесные | синяя жирная |
| 1.5.4 | сквозные | голубая |
| 1.5.5 | участковые | жёлтая |
| 1.5.6, 1.5.7 | сборные, сборно-участковые | голубая пунктирная |
| 1.5.8–1.5.12 | вывозные, передаточные, диспетчерские локомотивы, вагоны рабочего парка, подача по документам | коричневая |
| 1.6 | локомотивы | синяя пунктирная |
| 1.7.1–1.7.3 | восстановительные, пожарные, снегоочистители | зелёная |
| 1.7.4 | путевые машины | коричневая |
| 1.7.5 | путеизмерители, дефектоскопы | зелёная |
| 1.7.6–1.7.11 | автодрезины и далее до маломощных диспетчерских локомотивов и договоров | жёлтая |
| 1.7.12–1.7.17 | в ремонт и из ремонта, обкатка, опытные, негодные вагоны | коричневая |

| род | номера |
|---|---|
| **Пассажирские в международном, дальнем и местном сообщении** | |
| скорые круглогодичные | 1–150 |
| скорые сезонного и разового обращения | 151–298 |
| пассажирские круглогодичные | 301–450, 601–698 |
| пассажирские сезонные, разового назначения и детские | 451–598 |
| скоростные | 701–750 |
| высокоскоростные | 751–788 |
| скорые МВПС (кроме скоростных и высокоскоростных) | 801–898 |
| служебного (специального) назначения | 901–920 |
| туристические (коммерческие) | 921–940 |
| людские | 941–960 |
| грузопассажирские | 961–970 |
| почтово-багажные | 971–998 |
| **Пригородные** | |
| пригородные, приграничные пригородные (региональные) | 6001–6998 |
| скорые пригородные с резервированием мест | 7001–7098 |
| скорые пригородные и городские | 7101–7598 |
| служебного (специального) назначения | 7601–7628 |
| **Технические, без пассажиров** | |
| из пассажирских вагонов: со станций высадки в пункты формирования, оборота, на межрейсовый отстой и обратно | 5001–5398 |
| из пассажирских вагонов: межоперационный перестой | 5401–5498 |
| из пассажирских вагонов: на вагоноремонтные предприятия и обратно | 5501–5598 |
| передислокация новых вагонов, подсылка составов под пассажиров, из одного пункта приписки в другой | 5601–5798 |
| из пассажирских вагонов: на базы отстоя и обратно | 5801–5998 |
| МВПС: в депо приписки, на отстой, на другие станции посадки | 7631–7898 |
| МВПС в ремонт, передислокация, подсылка: пригородный | 7901–7988 |
| то же, дальнего следования | 7989–7998 |
| **Специализированные грузовые** | |
| рефрижераторные | 1001–1020 |
| контейнерные | 1021–1420 |
| контрейлеры | 1421–1440 |
| специализированные в универсальном подвижном составе | 1441–1450 |
| живность | 1451–1460 |
| уголь, руда, удобрения в кольцевых маршрутах | 1461–1810 |
| наливные в кольцевых и технологических маршрутах | 1811–1998 |
| **Грузовые** | |
| соединённые на один диспетчерский участок | 9201–9248 |
| соединённые на два | 9251–9298 |
| порожние 350–520 осей с одним локомотивом в голове | 9301–9498 |
| тяжеловесные; из них 8000 т — 9701–9750, 9000 т и более — 9751–9798 | 9501–9798 |
| сквозные | 2001–2998 |
| участковые | 3001–3398 |
| сборные | 3401–3468 |
| сборно-участковые | 3471–3498 |
| вывозные: на промежуточные станции и подъездные пути | 3501–3598 |
| передаточные: с одной станции на другую | 3601–3798 |
| диспетчерские локомотивы: уборка и подача на промежуточные станции | 3801–3898 |
| подача вагонов рабочего парка на перегон в «окно» | 3901–3978 |
| подача по перевозочным документам на примыкания на перегоне, внутристанционные передачи, на подъездные пути | 3981–3998 |
| **Локомотивы** | |
| толкачи для подталкивания: грузовых 4001–4148, пассажирских 4151–4188, хозяйственных 4191–4198 | 4001–4198 |
| резервные (и с не более 10 вагонами): от подталкивания грузовых 4201–4228, вывозных и передаточных 4231–4258, хозяйственных 4261–4298 | 4201–4298 |
| от (к) пассажирских, людских, почтово-багажных и грузопассажирских | 4301–4388 |
| от (к) пригородных | 4391–4398 |
| от (к) ускоренных, соединённых, сквозных, участковых, сборных, сборно-участковых | 4401–4698 |
| от (на) хозяйственных работ | 4701–4778 |
| рельсосмазыватели | 4779–4798 |
| от (к) вывозных и передаточных | 4801–4878 |
| от (к) маневровых работ | 4881–4898 |
| сплотки: грузовых 4901–4960, пассажирских 4961–4990, хозяйственных 4991–4994, маневровых 4995–4998 | 4901–4998 |
| **Хозяйственные** | |
| восстановительные | 8001–8048 |
| пожарные | 8051–8098 |
| снегоочистители и снегоуборочная техника | 8101–8198 |
| путевые машины: щебнеочистительные 8201–8248, выправочно-подбивочно-отделочные и рихтовочные 8251–8298, путеукладочные и путеразборочные 8301–8348, хоппер-дозаторные 8351–8398, рельсовозные 8401–8448, рельсошлифовальные 8451–8498, остальные 8501–8548 | 8201–8548 |
| путеизмерители, дефектоскопы, вагоны-лаборатории | 8551–8598 |
| автодрезины, мотовозы, ССПС | 8601–8698 |
| вода по хозяйственным документам | 8701–8748 |
| работники к месту работы и обратно: в МВПС или ССПС | 8751–8798 |
| то же, в вагонах с локомотивной тягой | 8801–8848 |
| маломощные диспетчерские локомотивы на перегоне | 8851–8868 |
| по договорам с транспортными организациями железных дорог | 8871–8898 |
| локомотивы, сплотки, МВПС в ремонт и из ремонта по грузовым документам | 8901–8918 |
| вагоны в ремонт и из ремонта по грузовым документам (составам из пассажирских вагонов нельзя) | 8921–8928 |
| обкатка локомотивов и вагонов | 8931–8948 |
| обкатка составов из порожних пассажирских вагонов и МВПС | 8951–8988 |
| опытные поездки | 8991–8998 |
| порожние негодные вагоны на заводы и в депо по особым документам | 9001–9098 |

На третьем фото номера хозяйственных поездов стоят на полстроки выше
названий (8001–8048 рядом с заголовком раздела). Если считать по строкам,
как выше, у каждого названия свой диапазон, а у заголовка раздела — нет,
как и у 1.7.4.

### Автоматические маршруты

![30](../images/signalling/30-auto-station.png)
30. **Автоматика станции** (30): маршруты на автодействии и, при
    настройке сервера «разрешена», поручённые автоматике поезда и насколько
    заранее она им задаёт; без АВТО/РУЧН по направлениям (это вид японского
    профиля).

![31](../images/signalling/31-auto-rules.png)
31. **Правила** (31): условие → маршрут, приоритет, «только если
    свободно»; для поручённых поездов и пустых станций.

![32](../images/signalling/32-auto-rule-dialog.png)
32. **Правило** (32): его диалог и проверка перекрытий.

![33](../images/signalling/33-auto-preview.png)
33. **Что сделает автоматика** (33): действия на ближайшие 15 минут для
    поручённых ей поездов, пропустить, сделать сейчас, забрать поезд.

![48](../images/signalling/48-server-profile.png)
48. **Профиль и автоматика на сервере** (48): профиль маршрута (только
    для чтения), правила, «Автоматика маршрутов» с тремя значениями, кто
    держит каждую станцию, что решает профиль (СНГ против Японии).

### Диагностика

![34](../images/signalling/34-diag-author.png)
34. **Проверка автора** (34): ошибки, предупреждения, заметки; перейти,
    исправить автоматически, скрыть.

![35](../images/signalling/35-diag-why-closed.png)
35. **Почему светофор закрыт** (35): дерево условий.

![36](../images/signalling/36-diag-inspector.png)
36. **Инспектор централизации** (36): ресурсы, маршруты, последние команды
    с их фазой и результатом.

![37](../images/signalling/37-diag-log.png)
37. **Журнал** (37): фильтры по станции, виду, инициатору; ответственные
    записи с причиной и счётчиком.

### Редактор светофоров

![38](../images/signalling/38-sig-editor.png)
38. **Светофор** (38): имя, станция, функции, линзы, указатели, АЛС; живой
    предпросмотр с ситуацией (маршрут, свободные блок-участки, следующий
    светофор, пригласительный) и получающимся показанием.

![39](../images/signalling/39-sig-table.png)
39. **Таблица показаний** (39): строки по порядку, шаблон, недостижимая
    строка помечена, вернуть к шаблону.

![40](../images/signalling/40-sig-lenses.png)
40. **Линзы модели RTS** (40): метки линз модели ↔ буквы и цвета.

### Редактор топологии

![41](../images/signalling/41-topo-sections.png)
41. **Секции и изостыки** (41): поверх схемы, добавить или убрать изостык.

![42](../images/signalling/42-topo-station.png)
42. **Станция и её парки** (42): имя, код ЕСР, граница, пути с полезными
    длинами, парки.

![43](../images/signalling/43-topo-layout.png)
43. **Правка раскладки** (43): ручки, список правок, пересборка с их
    сохранением, потерянные правки.

![44](../images/signalling/44-topo-routes.png)
44. **Таблица маршрутов** (44): сгенерированные маршруты, стрелки,
    охранные, скорость, автодействие, найден ли в `.rtsdb`, враждебные
    выбранному.

![45](../images/signalling/45-topo-stretch.png)
45. **Перегон** (45): пути, вид блокировки, двустороннее движение,
    блок-участки, АЛС.

![00](../images/signalling/00-kit-sample.png)
Легенда каждого элемента и состояния: 00.

## Этапы

Для каждого этапа: что он строит, где и когда он готов. Этап не готов, пока
не выполнено его «Готово, когда». Порядок следует `native-signalling.md`;
1а новый (не зависит от сервера), 9 собирает автоматику и график после
сетевой игры. Совет тестеров в силе: ничто, что меняет игру, не идёт
раньше, чем сетевая игра станет стабильной; этап 1 идёт с шагом 3
протокола v2 (оба — о владении состоянием), 1а, 2 и 3 могут идти раньше
него (игру они не меняют). 2а, коды АЛС по участкам поверх базы RTS
(движенец среди тестеров), меняет коды КЛУБ и идёт после этапа 2. 4а, АРМ отдельной программой, не требует ничего
из родной работы и может идти самым первым; 4б, тот же АРМ в браузере, —
после него, если попросят.

### Этап 1: централизация из `game_server.cpp`

**Строит.** `signalling/` с `infrastructure`, `state`, `commands`,
`reasons`, `occupancy`, `interlocking`, `world` (только режим RTS: без
родных светофоров, без правил). Секции у светофоров и предельных
столбиков (с направлением замыкания), глухие пересечения как взаимно
исключающие участки обоих путей, стрелки со временем перевода, машина состояний маршрута
(шаги 1–8), замыкание по приближению как сейчас (правила
2026-12-06/12-10) и новые правила за флагами (предварительное и полное
замыкание, прерываемая отмена, маневровый светофор, закрываемый хвостом,
двухступенчатое посекционное размыкание), очередь с причинами, `Command` с
`Actor` и формой ответственной команды, список изменений, проверки ввода и
лимит работы за тик.

**Переносит.** Из `game_server.cpp`: `HeldRoute`, `routes`, `locked`,
`leg_blocked`, `fit_to_occupancy`, `release_route`, `releasing`,
`waiting_routes`, часть `step_segments`, отвечающую за замыкание,
`open_signals` / `close_signals` (остаются адаптером RTS: разрешение →
ручной юнит открыт), сдвиг id маршрутов без поезда (уходит: у маршрутов
свои id). Ручной маршрут RTS 0x4619, отрезки `.rtsdb`, команды консоли
`route`/`junction` и запросы карты — всё становится `Command`.
`TrackTraveller::leave` и `Train::step` перестают писать
`JunctionState::occupied`/`clearance`: занятость берётся из
`OccupancyBuilder`; взрезы и желаемые стрелки становятся командами. Шаг
светофоров идёт по игровому времени.

**Файлы.** Новые: `include/openrts/core/ids.hpp` (идентификаторы,
перенесённые из `net/v2/ids.hpp`, где остаются псевдонимы; цель сборки
`openrts_ids`), `include/openrts/signalling/api/{view,extent,values}.hpp`
(цель сборки `openrts_signalling_api`), `include/openrts/signalling/{infrastructure,state,
commands,reasons,occupancy,interlocking,world,change_log,confirmations}.hpp`,
`signalling/src/*.cpp`, `signalling/CMakeLists.txt`, `tests/interlocking_test.cpp`,
`tests/deps_check.cmake` (`openrts.deps`).
Изменённые: `server/src/game_server.cpp` (−3 000 строк или около того),
`include/openrts/server/game_server.hpp`, `server/src/console.cpp`,
`simulation/src/track_traveller.cpp`, `simulation/src/train.cpp` (только
запись стрелок), `simulation/src/track_network.cpp`,
`include/openrts/simulation/track_network.hpp`, `simulation/src/signals.cpp`
(занятость от построителя), `ui/src/text_server.cpp` (причины).

**Готово, когда:**
- `server_test`, `content.server_kuban`, `signal_test`, `path_test`,
  `track_test` проходят без изменений, с теми же числами (режим RTS
  сохраняет поведение; флаги новых правил в режиме RTS выключены);
- `interlocking_test` на синтетических графах (фикстура `throat_track` и
  три новые: промежуточная станция, узловая станция с глухим пересечением
  (сделана как `test_diamond` в `signalling_route_test`), двусторонний
  перегон): отказанное задание ничего не меняет; каждый вид
  враждебности; защита охранными стрелками; предварительное и полное
  замыкание; выдержки отмены и прерванная отмена; порядок посекционного
  размыкания с «мигающей» секцией; порядок и причины очереди; текст
  каждого кода причины есть по-русски;
- никакой записи в `JunctionState` из шага поездов (тест шагает два поезда
  в обоих порядках и получает одно и то же состояние бит в бит: «Владение
  состоянием» 4 и 6);
- шаг светофоров по игровому времени: на скорости ×4 замыкание по
  приближению занимает 45 с реального времени на 180 с игрового;
- живой прогон на Кубани: маршруты задаются и отменяются с пульта и
  отрезками `.rtsdb`, как раньше;
- экземпляры: две установки маршрута дают два id экземпляра; отмена
  кончившегося экземпляра отвергается с названным живым экземпляром серии
  и его не трогает; следующее замыкание автодействия — новый экземпляр
  серии; ни один id экземпляра не используется повторно после сохранения и
  загрузки;
- порядок тика: маршрут, запрошенный в том же тике, в котором поезд
  вступает на его первую секцию, проверяется по этой занятости (отказ или
  ожидание, никогда не замыкание под поездом);
- неизвестная занятость: поезд игрока, молчащий дольше, чем позволяет
  экстраполяция, делает свои секции неизвестными; через них не замыкается
  ни один маршрут, их светофоры закрываются, посекционное размыкание ждёт,
  и всё восстанавливается по свежему положению;
- токены подтверждения: отказ для другого пользователя, другой сессии,
  других аргументов, просроченного или использованного токена, другого хэша
  инфраструктуры; изменившаяся ревизия затронутого объекта даёт новое
  подтверждение вместо выполнения; счётчик растёт только при выполнении;
- `openrts.deps` проходит: циклов нет; `openrts_simulation`,
  `openrts_trainplugin`, `openrts_net` не подключают `openrts_signalling`;
- каждый интерфейс, который называет поезд, принимает `TrainId` (64 бита).

**Состояние (2026-12-18), часть 1 из четырёх: настоящий маршрут как
`Infrastructure`.** Построено, ещё не выпущено. Сервер этим пока не
пользуется (часть 2), так что игра и пульты ведут себя как раньше.

- *Что есть.* `signalling/src/routes.cpp` (`find_routes`): поиск маршрутов
  вынесен из построителя планов станций в функцию над готовым графом.
  Нарисованные линии тренажёра и настоящие станции получают таблицы
  маршрутов из неё, с одним набором правил; хеш учебной линии не
  изменился, её записи проигрываются как раньше.
  `signalling/src/route_infrastructure.cpp` (`build_route`): граф из путей
  маршрута и его выведенных станций.
  `signalling/route/` (`openrts_signalling_route`, `build_route_line`):
  пути, вывод станций, схема каждой станции и инфраструктура одним
  вызовом; это библиотека, которая подключает симуляцию и схемы, сама
  `openrts_signalling` по-прежнему не подключает ни то, ни другое.
  `Infrastructure::routes_from` (таблица по начальному светофору) и
  `Infrastructure::find_route`, которую вызывают и централизация, и пульты
  (двух их копий больше нет).
  `tests/signalling_route_test.cpp` (`openrts.signalling_route`,
  `openrts.content.signalling_route`); его `--report <игра> [маршрут]
  [--slack N] [--variants N] [станция…]` печатает числа маршрута и секции,
  светофоры и маршруты станции.
- *Направления.* Куски пути связываются на каждой стрелке (остряки смотрят
  против обеих веток), и каждая связанная часть берёт направление, которое
  называют её светофоры «Н» и «Ч»; нечётное — +1. Где треугольник или
  петля этого не позволяют, одна ветка на минус (или плюс) закрывается для
  маршрутов (поезда на ней по-прежнему занимают свою секцию), и отчёт
  называет стрелку. Кубань: одна, стрелка 42 Староминской-Тимашевской.
  Сначала разрез ложится там, где связи замыкают петлю, только по их
  порядку; затем, петля за петлёй, он переходит на ту связь той же петли,
  при разрезе которой согласны больше светофоров «Н» и «Ч» (входные и
  выходные весят 3, остальные 1), если так разрезано не больше связей,
  выигрыш не меньше 6, ни у одной станции светофоры не согласны меньше и ни
  один входной не остаётся без пути на путь станции, а выходной — без
  выхода на перегон, если он был (`twists_by_names` в отчёте). Первый
  разрез оказался неверным у диспетчеров на Ильичёвске-I Павловска
  (2026-12-24): треугольник из двух горловин и парка В, путь 1Б от
  горловины Бараново к парку, 2Б от парка обратно к дальней горловине.
  Разрез падал на минус стрелки 9, выход 1Б к Бараново: Ч1Б брал нечётное
  направление и оставался без отправления, парк и линии за ним шли против
  своих литер. Литеры ставят разворот на стрелки 55/57 (ЧМ2Б и ЧМ2В
  смотрят друг на друга), и разрез теперь на плюсе стрелки 55, входе 2Б в
  парк. На Новокузнецке разрезы переходят на Новокузнецке-Восточном и с
  Новокузнецка-Сортировочного на один у Заводской-Сортировочной; Кубань,
  Успенск, Киевский ход и Чернышевск свои сохраняют.
- *Изостыки.* У каждого светофора с литерой и назначением (светофоры в
  пределах 3 м — один стык), на границе станции и в 50 м от остряков
  стрелки там, где ближе ничего нет (четверть куска между двумя стрелками,
  половина короткого): в файлах нет ни изостыков, ни предельных столбиков.
  Светофоры без литеры (логические головки, маркеры) и повторительные
  внутри станции («ПНI») секций не делят.
- *Секции.* У стрелки своя, «nСП»; часть пути между его светофорами —
  «NП» (вторая часть того же пути — «NП(2)»); кусок между входным
  светофором и горловиной — «<входной>П»; остальное — «К<tdb>». Это образцы
  имён построителя схем, но границы — централизации (светофоры и
  предельные столбики), а не рисунка, поэтому куски схемы берут секции из
  инфраструктуры через `RouteBinding` (часть 3), а не наоборот. Правки
  автора `section:` их переименовывают; несколько под одним именем
  становятся одной секцией.
- *Стрелки.* Номера — со схем (в файлах номеров нет); съезды находятся
  парами по встрече их веток на минус (вместе не длиннее 150 м).
- *Перегоны.* Путь вне границ всех станций, между двумя станциями или
  станцией и концом линии, поделённый на блок-участки у своих светофоров.
  Пути «I» (по умолчанию нечётный: по проходным светофорам, иначе по
  входному, к которому он ведёт), «II», «III»… Два блок-участка у станции
  названы так, как их рисует её схема («Н-1», «Н-2»), а блок-участок,
  который рисуют обе схемы, отвечает на оба имени (`Section::also`). Где в
  файлах проходной светофор есть только в одну сторону, граница в другую
  делается здесь (`als_only`).
- *Поиск.* Правила прежние (в том числе правила 5: маневровый маршрут в
  сторону перегона кончается за маневровым светофором на границе
  горловины, а где его нет — маршрута нет). Новое: между одними и теми же
  концами пути сортируются по числу стрелок на минусе, потом по длине;
  первый — основной и носит простое имя, следующие — «(вариант 2)»,
  «(вариант 3)» (`RouteSearch::max_variants`, 3). Проход отбрасывается,
  как только взял стрелок на минусе больше, чем лучший путь до того же
  места плюс `variant_slack` (2: ещё один съезд).
- *Кубань, замеры.* 610 км пути; 14 станций, 16 перегонов с 30 путями;
  2 224 узла, 2 415 рёбер, 1 305 секций (467 путевых, 555 стрелочных, 281
  блок-участок), 555 стрелок (123 съезда), 1 135 светофоров (886 из файлов,
  249 сделаны как границы для другого направления), 2 437 маршрутов.
  Время: пути 1,2 с, вывод станций 0,5 с, 14 схем 0,24 с, инфраструктура с
  маршрутами 14 мс. Такт `World`: 6 мкс на пустой линии, 17 мкс с 39
  поездами и 25 заданными маршрутами. Снимок всей линии: 67 кБ свежий,
  98 кБ с ними.

  | Станция | Стрелки | Светофоры | Приём | Отправление | Маневровые | Из них варианты |
  |---|---|---|---|---|---|---|
  | Краснодар-1 | 146 | 139 | 249 | 11 | 416 | 104 |
  | Краснодар-2 | 43 | 62 | 40 | 24 | 105 | 4 |
  | Витаминкомбинат | 10 | 20 | 14 | 14 | 34 | 0 |
  | Титаровка | 29 | 28 | 24 | 24 | 58 | 0 |
  | Ведмидивка | 27 | 36 | 26 | 26 | 65 | 6 |
  | Тимашевский обход | 66 | 60 | 38 | 38 | 142 | 6 |
  | Тимашевская-1 | 23 | 34 | 28 | 28 | 76 | 0 |
  | Брюховецкая | 13 | 21 | 16 | 16 | 34 | 0 |
  | Новоминская | 11 | 17 | 12 | 12 | 26 | 0 |
  | Придорожная | 21 | 37 | 52 | 4 | 76 | 0 |
  | Каневская | 34 | 37 | 20 | 20 | 66 | 0 |
  | Деревянковка | 16 | 28 | 20 | 20 | 43 | 0 |
  | Албаши | 29 | 52 | 38 | 14 | 85 | 0 |
  | Староминская-Тимашевская | 87 | 62 | 68 | 63 | 252 | 48 |

  Поездной маршрут от одного маршрутного светофора до следующего считается
  приёмом, поэтому у длинной станции с маршрутными светофорами
  (Придорожная, Краснодар-1) отправлений мало. Краснодар-1: 676 маршрутов;
  больше всего путей между двумя концами — 9, а 104 пути после третьего
  отброшены. С `variant_slack` 4 у неё 777 маршрутов, с запасом 8 и 50
  оставленными путями — 1 066 (3 099 на всей линии): таблицу держат
  небольшой маршрутные светофоры, предел нужен для других маршрутов.
- *Известные пробелы.*
  - Глухие пересечения: закрыто 2026-12-20, два маршрута через одно
    исключают друг друга («Состояние (2026-12-20): глухие пересечения»,
    ниже).
  - Краснодар-1 — Краснодар-2: файлы относят нечётный путь до вынесенной
    стрелки к границам Краснодара-2, за его же входным светофором. Поэтому
    этот путь — станционные секции («К750»…), а у перегона один путь;
    отправление с Краснодара-1 по нему кончается на границе соседа, и
    направление проверять не у чего. Границы, которые просто заходят за
    входной светофор, обрезаются по светофору.
  - Путь «2С» и стрелка 2 оба просят имя «2СП»: его получает более
    длинная секция, другая — «2СП(2)», пока автор одну не переименует.
  - `Station::left`/`right` держат по одному перегону в каждую сторону
    (тот, где больше путей); остальные перегоны узловой станции есть, но
    списки пультов их пока не показывают.
  - `Node::x`/`y` (сетка схемы) не заполнены: часть 3 берёт их из схем.
- *Осталось от этапа 1:* часть 3 — пульты на настоящих станциях; часть 4
  — одна система маршрутов (переносы и список «Готово, когда» выше).

**Состояние (2026-12-18), часть 2 из четырёх: сервер ведёт это на
настоящем маршруте.** По умолчанию выключено: `openrts-server
--signalling-route`. Без ключа в сервере ничего не меняется (сообщения,
сохранения, такт).

- *Что есть.* `server/src/signalling_route_host.cpp`
  (`SignallingRouteHost`): при старте строится линия маршрута
  (`build_route_line`, по пути, который сервер уже загрузил), и рядом с
  игрой работает `World`. `signalling/src/occupancy.cpp`
  (`OccupancyBuilder`): место поезда на пути игры (векторные узлы TDB и
  метры, `GameServer::train_places`) превращается в рёбра под ним, первым
  — ребро головы. Если маршрут не даёт линии (нет станции с путями), в
  журнал пишется строка, и сервер работает без централизации.
- *Шаг сервера*, после такта игры:
  1. поле: протяжённость каждого поезда; поезд игрока, который по
     последним данным двигался и от которого место не приходит 5 с
     (столько сервер ведёт поезд дальше сам), неопределён, его секции
     «неизвестны»; стрелки игры против стрелок централизации (ниже);
  2. такты `World`, десять в секунду **игрового времени** сервера:
     скорость игры и её пауза — они же у линии, ни один пульт этими
     часами не управляет; не больше 20 тактов за шаг, долгая остановка
     сервера не отыгрывается;
  3. игра следует за централизацией (адаптер RTS, ниже); строки журнала
     идут в журнал сервера («централизация, Брюховецкая: …»).
- *Стрелки.* Мир стартует с каждой стрелкой там, где она в игре
  (`World::set_switch`). Стрелка, которую переводит централизация,
  ставится на пути сервера, когда доходит (`GameServer::set_junction`,
  игрокам сообщается как любая). Стрелка, которую централизация держит
  (замкнута в маршруте, заблокирована), запирается в игре: переводы
  игроков и собственные поезда сервера её не трогают. Стрелка, которая в
  игре стоит не так, как в централизации:
  - на ней поезд, и он на том пути, куда она теперь ведёт: **взрез**
    (`Field::run_through` и `Field::thrown`: тревога, контроля нет,
    остряки там, где их оставили колёса; контроль возвращается, когда
    поезд сойдёт со стрелочной секции);
  - на ней поезд, но не так (игра возвращает стрелку в исходное за
    хвостом): стрелка игры ставится обратно;
  - она свободна: **команда `ThrowSwitch`** от имени сервера, проверяется
    как любая (стрелка игры пока остаётся переведённой; при отказе
    возвращается, журнал говорит почему). (До части 4 так же переводили
    стрелки и прежние маршруты сервера; теперь они запрашивают
    централизацию, см. ниже.)
  Где игра не принимает положение централизации (стрелку держит прежний
  маршрут), у стрелки нет контроля, пока не примет.
- *Сигналы.* Сигналы RTS остаются у своих узлов (`SignalSystem`).
  Станционный светофор, который открывает централизация, открывается
  по-RTS-овски, если его узел ручной и диспетчер не закрепил показание:
  у поездного маршрута узел становится `open` (горит по своим скриптам,
  пока его не проедет поезд), маневровый белый держит RESTRICTING,
  пригласительный — STOP_AND_PROCEED. Когда централизация закрывает,
  узел возвращается в ручной. Сигналы автоблокировки и узлы, которые база
  маршрута оставляет автоматическими, не трогаются. Поэтому показание на
  пульте и на мачте может различаться (своё у централизации, своё у
  скрипта RTS) до этапа 5; «открыт» и «закрыт» совпадают.
- *Поезда.* Номер и вид — из списка поездов сервера: вид по номеру, как
  на железных дорогах СНГ (1–998 пассажирский, 6001–6998 и 7001–7998
  пригородный, 1001–3998 грузовой), иначе по подтипу поезда.
- *Консоль сервера*: `signalling` (состояние и время шага), `stations`,
  `trains`, `routes <станция> [<светофор>]`, `route <станция> <светофор>
  <конец> [shunt]`, `cancel <станция> <светофор>`, `switch <станция>
  <номер> plus|minus`, `snapshot` (состояние мира каноническим JSON5 в
  `<data>/signalling/`). Команды подаются как `Command` роли сервера,
  ответы на них идут в журнал.
- *Кубань, замеры.* Линия строится за 0,76–0,78 с при старте (вывод
  станций, схемы, граф; путь — тот, что уже у сервера). Все 555 стрелок
  привязаны к стрелкам игры, 626 станционных светофоров — к своим узлам
  (все ручные по умолчаниям базы маршрута: закрыты до маршрута). Шаг
  централизации занимает в среднем 0,02 мс (самый долгий 0,14 мс) с
  поездом на линии.
- *Проверки.* `openrts.signalling_route` (занятость по местам, стрелка,
  переведённая в поле, стартовые положения);
  `openrts.content.signalling_server` на Кубани: линия при старте; приём,
  запрошенный с консоли (Брюховецкая, «Ч → IIП»), открывает узел и
  запирает стрелки маршрута в игре; поезд TRAFFIC, который ведёт сервер,
  поставленный за 1,2 км до светофора, въезжает по нему; сигнал
  закрывается за головой; маршрут использован и разомкнут, стрелки
  отперты; свободная стрелка, переведённая в игре, принята, удержанная —
  возвращена; снимок. Живой запуск `openrts-server --signalling-route` с
  командами консоли.
- *Пока нет.* Состояние мира не сохраняется с расстановками сервера
  (после перезапуска оно начинается заново: стрелки из игры, маршрутов
  нет). Стрелка, замкнутая в маршруте и взрезанная поездом, взрезом не
  считается (запертую стрелку игра не двигает). Путь Краснодар-1 —
  Краснодар-2 — как в пробелах части 1 (глухие пересечения: 2026-12-20,
  ниже). Дальше шли пульты
  (часть 3) и прежние маршруты сервера (часть 4), см. ниже.

**Состояние (2026-12-18), часть 3 из четырёх: пульты на настоящих
станциях.** Собрано, ещё не выпущено. Только с `openrts-server
--signalling-route`.

- *Файлы линии.* `console_files()` (`signalling/route_line.hpp`) пишет
  линию маршрута так же, как пишется учебная: `line.json5` (станции,
  перегоны, файл схемы каждой станции и её `shapes` — ломаная каждого
  ребра на схеме, по ней рисуется полоса маршрута: у узлов настоящей
  линии своего места на сетке нет), `infrastructure.json5` (граф текстом,
  `signalling/src/infra_text.cpp`; пульт строит из него ту же
  `Infrastructure`, с тем же хэшем) и по схеме на станцию. Кубань: 16
  текстов, 782 кБ, уходят один раз при входе пульта; пишутся за 17 мс,
  читаются за 28 мс.
- *Комната.* `SignallingRouteHost` держит `sim::Room` с
  `Options::outside`: поле тренажёра — от хоста (занятость, стрелки и
  сигналы приходят из игры), время — сервера, записи и перезапуска нет:
  настоящая линия даёт снимок и протокол. Сообщения пультов — те же, что
  на учебной линии (`wire::Type`); пульт прежней сборки получает отказ со
  строкой, почему.
- *Места и управление — как в игре.* На станцию один ДСП, на участок
  один ДНЦ (место ДНЦ — с паролем диспетчера сервера). Станция, которой
  никто не управляет, хранит заданное: автоматика маршрутов там не задаёт
  (`signalling auto <станция>|all on|off` в консоли сервера). ДСП
  запрашивает станцию, ДНЦ или сервер отдаёт её, ДСП принимает. Место
  ждёт 60 с пульт, потерявший связь, и пульт, вернувшийся на связь,
  сохраняет станцию, которой управляет (`Room::take_seat` не снимает с
  места того, кто просит своё же место); `signalling seats`, `signalling
  free <имя>`.
- *Поезда.* Список хоста — каждому пульту (номер, кто ведёт, где и что
  делает): его показывает окно «Линия». «Задать номер поезда» — только у
  ДНЦ и меняет только номер.
- *Пульт.* То же рабочее место, что в тренажёре; «Линия» на месте
  «Тренажёра» (время сервера, поезда, неисправности, случившиеся в игре,
  места). У пульта на карте сервера — строки «Централизация: …» у
  светофоров и стрелок станции (`map_signal`, `map_route`, `map_cancel`,
  `map_switch`, `map_throw` в `SignallingRouteHost`): те же `Command`,
  что шлёт пульт.
- *Раскладка схемы.* Схема станции для пульта строится с
  `diagram::console_spacing` (`BuildOptions`, «Этап 1а» ниже): столбцы
  через 1,5 и ряды через 2,2 единицы, у каждой подписи своё место, имена
  соседей — над их перегонными концами. Окно станции рисует по `scale`
  самой схемы; «по окну» не опускается ниже 0,9 той единицы, при которой
  подписям хватает места (20 px): станция крупнее прокручивается и
  открывается на рядах перегонных концов. Первая настоящая станция у
  тестеров была «кашей из стрелок и светофоров» при 19 px на столбец;
  теперь она занимает ширину окна, и ни одна подпись не лежит на другой
  (Брюховецкая — 28,8 px на единицу в части схемы экрана 1920 px).
- *Выезд за границу станции* («Выезд за входной»; движенцы среди
  тестеров: по виду перегона). `beyond_kind()` (`commands.hpp`):
  - правильный путь двухпутного перегона — устное разрешение ДСП: один
    шаг, причина не спрашивается, протокол пишет «устное разрешение ДСП»
    (ДНЦ — где станцией управляет он). Путь перегона закрыт для
    отправления, пока состав не вернётся за входной; тогда разрешение
    снимается само;
  - однопутный перегон и неправильный путь двухпутного с двусторонней АБ
    — ключ-жезл перегона: ответственная команда (два шага, причина,
    счётчик). Ключ — строка в ячейке перегона на пульте («в аппарате» с
    «Изъять ключ-жезл…», «изъят …, у машиниста состава от …» с «Вставить
    ключ-жезл»). Пока он изъят, перегон замкнут с обеих сторон: на него
    не отправляют, направление не меняют; вставлен — перегон свободен;
  - неправильный путь с односторонней АБ — телефонные средства связи и
    бланк ДУ-50, не сделано: команда отклоняется со строкой об этом
    (будет на вкладке бланков). Такой путь помечает
    `StretchTrack::one_way` (у перегона линии — `one_way: true`); его
    направление не меняется (`ReasonCode::stretch_one_way`). У перегонов
    настоящего маршрута такой пометки нет: каждый путь считается
    двусторонним. Для Kuban_RTS так и есть (подтверждено движенцами
    среди тестеров, 2026-12-18: односторонней автоблокировки там нет,
    все двухпутные перегоны — с двусторонней).
  Во всех случаях сначала спрашиваются два согласия: ДСП соседней
  станции (куда ведёт перегон) и ДНЦ. Где на месте никого нет, согласие
  даёт сервер, со строкой в протоколе; бот-ДСП и бот-ДНЦ тренажёра
  отвечают сами. До последнего согласия ничего не замыкается
  (`RouteInstance::consent_missing`; `ConsentBeyond`).
  `Settings::beyond_consent` (по умолчанию включено; `beyond_consent:
  false` в сценарии выключает запрос для урока). Пути выезда
  (`Route::beyond_entry`) находятся у каждого входного, до которого
  доходит маневровое передвижение, стоит ли у границы маневровый
  светофор или нет; они стоят после таблицы маршрутов и в хэш не входят,
  поэтому записи учебной линии проигрываются, как раньше. Кубань: 241
  путь за 54 из 57 входных.
- *Проверки.* `openrts.signalling` (`test_beyond_entry`: три вида, оба
  согласия, отказ, согласия сервера в протоколе, ключ вставлен, состояние
  туда и обратно); `openrts.signalling_replay` (шесть записей: хэш и
  правила учебной линии прежние); `openrts.signalling_net` (комната
  настоящей линии); `openrts.content.signalling_route` (файлы пультов
  читаются обратно; полосы: всем 28 963 станционным рёбрам маршрутов есть
  место, 2 437 из 2 437 маршрутов рисуются целиком);
  `openrts.content.signalling_server` (место пульта, место, запрошенное
  снова, вызовы пульта на карте); `openrts.diagram_builder` и его тест на
  контенте (схема для пульта: ни одна подпись не лежит на другой при
  своей единице, Брюховецкая — в 1 480 px, по всему маршруту не больше 6
  пар: сейчас 4 из 1 548 подписей). Вживую: `openrts-server
  --signalling-route` на Кубани с `openrts-arm --connect` на Брюховецкой
  и Каневской — маршрут, заданный с пульта, открывает сигнал игры, поезд
  сервера въезжает по нему, маршрут размыкается; снимки делает сама
  программа.
- *График движения (ГИД).* Поезда настоящей линии — игроков и сервера:
  тренажёр их не двигает, поэтому события графика находятся из состояния
  централизации после каждого такта, по секциям, которые занимает поезд
  (`signalling/sim/graph_watch.cpp`). Поезд, увиденный впервые, появился;
  простоявший три секунды — прибыл (на станцию, на пути которой стоит,
  иначе — в точку перегона) и отправляется, когда трогается; станция,
  пройденная без остановки, — проследование (в середине времени, пока
  голова была на станции); проходной светофор на перегоне — точка
  перегона; поезд, которого больше нет на путях линии, убыл (на станции,
  где была его голова), а вернувшийся начинает новую нитку. Место вдоль
  линии — собственный потенциал графа (`at_mm` станций и узлов). Пометки
  — те же, что на тренажёре: слова диспетчеров и поезд у закрытого
  входного; время хода больше нормы отмечается там, где в файле линии у
  перегона есть `running`, а у настоящего маршрута его пока нет.
  Станции, лежащие вдоль линии близко (два парка узла, обход), держат
  наименьший промежуток между своими линиями на графике и на мини-схеме
  рядом: имена не ложатся друг на друга. Вживую на Кубани: поезд сервера
  стоит у закрытого Ч Брюховецкой, пометка «у Ч» растёт над ниткой,
  маршрут с пульта завершает её, нитка доходит до линии станции; пульт,
  севший позже на другой станции, рисует тот же график. Перезапуск
  сервера график не переживает.
- *Пока нет.*
  Вид ДНЦ рисует станции в один ряд (разветвлённой линии нужен свой).
  Пульту с другого компьютера пароль диспетчера нужен и для места ДСП. У
  пульта на карте удалённого диспетчера — только текстовые команды.
  Охранные стрелки не замыкаются (вопрос у тестеров).

**Состояние (2026-12-19), часть 4 из четырёх: одна система маршрутов.**
Сделано, ещё не выпущено. Только с `openrts-server --signalling-route`;
без ключа маршруты сервера — свои, как раньше, и этот код не тронут (он
уйдёт, когда переключится умолчание, а это решение пользователя).

- *Что изменилось.* Когда централизация работает, собственные маршруты
  сервера — не второй набор замыканий рядом с ней. Каждый из них —
  **путь следования** по колее (векторные узлы и метры: `RouteLeg`), и
  его запрашивают у централизации (`GameServer::RouteSystem`, реализует
  хост; `signalling/way.hpp`, `way_over`):
  - отрезки пути следования становятся рёбрами графа в порядке
    движения;
  - у каждого станционного светофора на пути находится маршрут таблицы,
    который идёт от этого светофора вдоль пути (по своим рёбрам), и
    запрашивается по собственному номеру (`SetRoute::route`: путь может
    быть вторым из нескольких между теми же концами). Путь, который
    кончается внутри маршрута, запрашивает маршрут целиком;
  - стрелка, которую не покрывает ни один маршрут (до первого светофора,
    за последним маршрутом), переводится отдельно (`ThrowSwitch`):
    установлена, но не замкнута — как при движении без маршрута в
    жизни;
  - для отправления на перегон, который идёт в другую сторону,
    запрашивается смена направления (`ChangeDirection`), когда путь
    перегона свободен и на него ничего не отправляется с другого конца;
    маршрут ждёт её в очереди централизации, запрос повторяется, пока
    он ждёт.
  Команды идут от имени сервера, ответы — в журнал («централизация:
  поезд 2001, маршрут Ч → IIП: выполнено»).
- *Что идёт через это.* Всё, что держало путь: консольные `route <поезд>
  <светофор…>` и `route from` (маршрут без поезда), «Задать маршрут» и
  «маршрут сюда» на карте окна сервера и удалённого диспетчера, ручной
  маршрут поезда (0x4619), `track.route` модов на Luau и участки
  `.rtsdb` (`segment`). Участок прокладывается по своим ответвлениям
  (`lay_route_along`), стрелки переводит централизация; в базе маршрута
  вида нет, поэтому участок, чей путь в таблице есть только маневровыми
  маршрутами, запрашивается маневровым порядком. `junction <узел>
  <ветвь>` (консоль, карта, мод) запрашивает у централизации её
  стрелку: отказ с причиной, если её держит маршрут, занята её секция
  или она заблокирована; иначе она переводится там, а стрелка игры
  следует, когда стрелка централизации дошла.
- *Что остаётся у сервера.* Сам путь следования: остаток расстояния,
  который рассылается игрокам (0x4619), ток по маршруту на станции
  стыкования, очередь участков и их состояния, линия маршрута на карте.
  Того, что есть у централизации, он не переводит, не держит и не
  открывает: ни стрелки игры, привязанной к её стрелке, ни сигнального
  узла, привязанного к её светофору. Путь вне графа (стрелка без стрелки
  централизации, светофор без её узла) держится и открывается
  по-старому, в том же маршруте.
- *Конец пути следования.* Пройден до конца: ничего не отменяется,
  маршруты размыкаются за поездом. Брошен (`route <поезд> cancel`,
  отмена участка, удаление поезда): его маршруты отменяются по правилам
  централизации, с выдержкой времени, если поезд на участке приближения
  (3 мин поездной, 1 мин маневровый); прежнее удержание стрелок «ещё N
  с» не делается. Путь, запрошенный повторно, сохраняет свои маршруты и
  запрашивает только новое; изменённый — отменяет то, чего в новом нет.
  Участок, отменённый до конца предыдущего, сохраняет маршруты той
  части.
- *Что отвечает.* Путь отклоняется словами централизации, если от
  станционного светофора на нём нет маршрута таблицы вдоль пути («у
  централизации нет маршрута от светофора Ч (Брюховецкая) по этому пути
  следования; от него есть: …»), если у проверки маршрута есть причина,
  которая сама не пройдёт (враждебный маршрут, заблокированная секция),
  если стрелка вне маршрутов замкнута, заблокирована или под поездом.
  Причина, которая пройдёт (занятая секция, направление перегона),
  ставит маршрут в очередь централизации, и ответ это говорит;
  собственный список ожидания сервера нужен только для того, что
  находит его прежняя проверка. Предпросмотр на карте говорит то же до
  щелчка.
- *Приём по пригласительному* этими командами отклоняется: в
  централизации это ответственная команда (причина, два шага, кнопка
  удерживается), её подают с пульта дежурного.
- *Кубань, замеры.* 828 станционных маршрутов базы дают 1 656 путей (в
  обе стороны): 1 523 идут вдоль поездных маршрутов таблицы, 102 — только
  вдоль маневровых (от маневровых светофоров), 31 проходит светофор, от
  которого вдоль пути нет маршрута (Краснодар-1 «ЧМII» 12 и «ЧМI» 1,
  Тимашевский обход «Н» 8 и «Нд» 8, Ведмидивка «Ч» 1 и «ЧД» 1): такие
  участки ждут с причиной. Вне графа нет ни одного.
- *Проверки.* `openrts.signalling_route` (`test_way`: путь с перегона на
  путь станции, через станцию до следующей, от светофора без поезда, из
  горловины с одной стрелкой, чётное направление, маневровый порядок
  мимо входного, вне графа; маршруты запрошены по номерам; текст
  команды хранит номер). `openrts.content.signalling_server` на Кубани:
  консольный маршрут поезда запрошен у централизации и стоит от
  входного, узел открыт, стрелки маршрута заперты в игре, сервер ни
  одной не держит; запрошенный дважды стоит один раз; отменён — светофор
  закрывается сразу, маршрут размыкается через 3 мин централизации;
  задан снова — поезд под управлением сервера прибывает, маршрут
  размыкается за ним; маршрут без поезда от светофора и его отмена;
  маневровый порядок мимо входного отклонён; числа по станционным путям
  выше (не меньше 95 из 100 с маршрутами); перевод с консоли стрелки,
  замкнутой в маршруте, отклонён с именем маршрута. Живой запуск
  сервера: `route 1 <светофор>`, его отмена, `segment 1 2034` («Ч => 2
  путь»), его отмена, следующий участок ждёт 3 мин отмены и затем
  задаётся сам, с переводом своих стрелок.
- *Список «Готово, когда» этапа.* Без ключа тесты сервера проходят с
  теми же числами (`server_test`, `content.server_kuban`, `signal_test`,
  `path_test`, `track_test`); собственные тесты централизации, игровое
  время, экземпляры, порядок такта, неизвестная занятость,
  подтверждения и зависимости — части 1–3; живой запуск на Кубани с
  маршрутами с консоли и участками — выше. Не сделано:
  `TrackTraveller::leave` и `Train::step` по-прежнему пишут `occupied` и
  `clearance` стрелок (код поездов — авторский; централизация берёт
  занятость из мест поездов и эти флаги не читает), и в
  `game_server.cpp` остаются прежние маршруты для сервера без ключа.
- *Пока нет.* Состояния централизации в сохранениях сервера. Строка
  участков по-прежнему считает стрелки централизации переведёнными
  («переведено стрелок: 5 из 5»), пока их маршрут ждёт. Перевод стрелки
  самим игроком из кабины — как в части 2 (следуем, где стрелка
  свободна; где её держит маршрут, не даёт замок игры). Команды сервера
  — над любым местом: маршрут, запрошенный с консоли сервера, задаётся и
  на станции, которую держит ДСП, а журнал называет сервер.

**Состояние (2026-12-20): глухие пересечения.** Построено, ещё не
выпущено. Тестер на сервере увидел на Новокузнецке-Восточном два
встречных маршрута через глухое пересечение, заданные сразу, оба
светофора открыты. Правило теперь, для каждого маршрута и в каждом
режиме: через глухое пересечение — только один путь за раз.

- *Находятся по геометрии* (`simulation/diamonds.hpp`, `find_diamonds`,
  один раз на `TrackNetwork`: `network.diamonds()`): два векторных узла
  TDB, оси которых пересекаются в плане, без стрелки между ними, на
  одной высоте (в пределах 1,5 м: путепровод или мост над путём — не
  пересечение; самый низкий путепровод на установленных маршрутах — 5,7
  м по высоте, все пересечения — ±0,00 м). Не считаются: пересечения
  под углом меньше 1°; два узла, выходящие из одной стрелки и
  сходящиеся ближе к ней, чем они негабаритны друг другу (ветви одной
  стрелки, это её собственная секция: одно такое у Львова, 1,5°); пути
  поворотного круга (узел, соединённый только с концевыми узлами: его
  диаметры пересекаются в центре, маршруты по ним не идут). Где у
  маршрута есть CrossoverItems, каждая их пара — тоже пересечение; пара,
  чьи линии в геометрии не пересекаются (так нарисованы двойные
  перекрёстные стрелки), остаётся: автор её отметил.
- *Его участок* на каждом пути: пока ось другого пути ближе 4,1 м
  (правило предельного столбика стрелок: два экипажа габарита СНГ 3,4 м
  на осях в 4,1 м друг от друга оставляют 0,7 м). Для прямых путей под
  углом θ это 4,1 / sin θ в каждую сторону от точки пересечения: 37 м
  для пересечения 1/9 (6,3°), 20,7 м при 11,5°, 4,1 м для прямого; не
  больше 150 м и не дальше концов узла; соседние узлы другого пути
  учитываются (участок через конец узла продолжается).
- *Централизация* (`--signalling-route`). Построитель режет рёбра пути
  на концах каждого участка и держит рёбра обоих участков как
  **пересечение** (`Infrastructure::crossings`, проходы каждого маршрута
  — в `crossings_of`). Секции остаются прежними: сделать оба участка
  одной секцией пробовали и отказались — на Новокузнецке это слило
  цепочки перекрёстных стрелок в секции из 13 и 16 стрелок и одну
  секцию через две станции. Маршрут не задаётся, пока маршрут держит
  секцию участка другой стороны («враждебный маршрут Н → 3П») или на
  этом участке стоит поезд («секция 3П занята (поезд 2002)»): как для
  секции, занятой или замкнутой на его собственном пути, запрос с
  пульта отклоняется с причиной, собственный маршрут сервера ждёт в
  очереди. Маршрут, заданный до того, как поезд вошёл на другую
  сторону, не открывает светофор, пока поезд не уйдёт. Текст
  инфраструктуры несёт `crossings`, и хеш с ними меняется: **пульты
  нужно обновить вместе с сервером** (собранный раньше скажет «построена
  другой версией»). `RouteBuildOptions::diamonds` выключенным строит без
  них (для сравнения).
- *Прежние маршруты сервера* (без `--signalling-route`): путь через
  глухое пересечение отклоняется, пока маршрут другого поезда или
  маршрут без поезда держит участок другого пути (от хвоста его поезда
  и дальше; отменённый маршрут держит его, пока удерживается после
  отмены, 3 мин с поездом перед ним) или на нём стоит поезд: «маршрут
  поезда %s пересекает этот путь на глухом пересечении», «маршрут %s
  (без поезда) пересекает…», «поезд %s стоит на глухом пересечении
  этого пути»; предпросмотр на карте показывает это с плашкой
  враждебного маршрута или поезда. Это в `leg_blocked`, поэтому
  действует для каждого пути, который через неё задаётся: маршруты
  консоли, карты, участки, маршруты без поезда, моды. Простой ручной
  маршрут RTS по длине (0x4619 без системы маршрутов) не проверяет
  никаких других маршрутов, как и раньше. С централизацией проверка —
  её.
- *Резервирование путей следования* (`simulation::Dispatcher`): разрешение
  пути останавливается перед участком пересечения, пока резерв другого
  пути (от его хвоста до его разрешения) или поезд накрывает участок
  другого пути; стрелки, зарезервированные дальше, отпускаются, а
  `blocked_by` называет поезд.
- *Линия тренажёра* (`--signalling-line`) — придуманная линия без
  геометрии путей: глухих пересечений на ней нет, если автор не
  поставит их сам (`RouteTrack::diamonds`).
- *Установленные маршруты* (`openrts-signalling --root <игра> --route
  <м> --diamonds`, только чтение; `--no-crossings` строит централизацию
  без них, `--items a,b,…` берёт объекты TDB светофоров и проверяет их
  маршруты парами). «Проверено»: пересечения, у которых есть пара
  маршрутов, по одному через каждый путь, без общих секций и без
  стрелки, нужной им в разных положениях, так что между ними только
  пересечение; заданы в новой централизации, первый стоит, второй
  запрошен:

  | Маршрут | Пересечений | из них CrossoverItems | только объекты | путепроводов отброшено | поворотных кругов отброшено | проверено | стояли оба раньше | теперь |
  |---|---|---|---|---|---|---|---|---|
  | Chernyshevsk_RTS | 37 | 32 | 0 | 4 | 0 | 34 | 33 | 0 |
  | DZHD | 0 | 0 | 0 | 0 | 0 | 0 | | |
  | Kievskij_hod_RTS | 119 | 69 | 49 | 17 | 178 | 70 | 62 | 0 |
  | Kuban_RTS | 7 | 7 | 0 | 0 | 0 | 7 | 6 | 0 |
  | Lviv | 82 | 25 | 0 | 20 | 1 | централизации нет (в файлах нет станций) | | |
  | Malohitovka | 0 | 0 | 0 | 2 | 153 | 0 | | |
  | Novokuznetsk | 36 | 36 | 0 | 8 | 0 | 35 | 35 | 0 |
  | Pavlovsk_RTS | 15 | 11 | 3 | 13 | 0 | 11 | 9 | 0 |
  | Stepy_Priazovya | 14 | 9 | 0 | 0 | 0 | 14 | 14 | 0 |
  | TestRoute_RTS | 4 | 3 | 0 | 0 | 0 | 0 (маршрутов через них нет) | | |
  | Uspensk_RTS | 34 | 23 | 0 | 3 | 460 | 34 | 33 | 0 |

  У остальных пересечений такой пары нет: каждая пара через них имеет
  общую секцию или стрелку в разных положениях (двойная перекрёстная
  стрелка, все пути которой в одной стрелочной секции: Киев 44, Павловск
  3), или у одной стороны нет маршрута. Все пересечения лежат в графе
  централизации. Просмотренные пересечения, найденные только по
  геометрии, — центры двойных перекрёстных стрелок (узлы 21,1 м под
  6,3°) и перекрёстных съездов (75 м под 12,6°), каждый между четырьмя
  стрелками, и несколько длинных путей, пересекающихся в одном уровне.
- *Новокузнецк-Восточный.* Место тестера — пересечения 4 и 5 списка
  маршрута, двойные перекрёстные стрелки в секциях 9СП (узлы TDB 482 и
  486) и 31СП (513 и 515), 6,3°, участки по 21,1 м (весь средний кусок
  стрелки). Маршрутов его светофоров через два пути одного из них,
  парами: 289; первый стоял один в 195; второй стоял вместе с ним в 153
  раньше (НТ → 6ГП с Н → 4БП, НТ с ЧБ4 или ЧБ5 → 14П(2), ЧБ1–ЧБ3, ЧГ1,
  ЧГ2, ЧГ4, ЧГ5 → за М31 с Н или ЧБ4/ЧБ5, Н → 1ГП с НТ → 6ГП или
  ЧГ4/ЧГ5 → за М31, ЧГ1 → К474 с НТ, Н, ЧГ4, ЧГ5), теперь ни в одной.
  Головы T_Always_W и маршрутные указатели из списка тестера —
  не светофоры централизации.
- *Проверки.* `openrts.path` (`test_diamonds`: два пути, пересекающиеся
  под 0,2 рад, найдены как одно пересечение, участки по 20,7 м в каждую
  сторону; на +6 м — путепровод, не пересечение; Dispatcher: второй путь
  удержан перед участком, пока резерв первого или поезд накрывает другой
  путь, и пущен после). `openrts.signalling_route` (`test_diamond`:
  линия с одной станцией, её пути 3 и II пересекаются; секции те же, что
  без пересечения; пересечение читается из текста с тем же хешем;
  НД → IIП отклонён, пока стоит Н → 3П, задаётся после его отмены; поезд
  на участке пути 3 закрывает НД; маршрут сервера под ним ждёт и
  задаётся, когда поезд ушёл). `openrts.server` (`diamond_routes`:
  маршруты карты через пересечение отклоняются, пока стоит маршрут
  другого пути или удерживается после отмены, и пока там стоит поезд;
  по-русски тоже; после — задаются).
- *Пока нет.* Схема не рисует простое глухое пересечение особо (линии
  двух путей пересекаются, как лежат); перекрёстный стрелочный перевод
  она с 2026-12-20 рисует одним знаком (этап 1а, «Перекрёстные
  переводы»). Поезд, проехавший запрещающий на пересечение, виден
  только по занятости.

### Этап 1а: построитель схемы станции

**Строит.** Раскладку `diagram/` (`slice`, `build`, правки как
ограничения), станции, пути и парки из меток и `.rtsdb` (шаг вывода 4, в
`signalling/derive_stations.cpp`), `openrts-signalling --layout <station>
--png` для проверки.

**Файлы.** Новые: `include/openrts/diagram/layout.hpp`,
`diagram/src/{slice,rows,columns,crossings,edits}.cpp`,
`diagram/CMakeLists.txt`, `tools/signalling-check/`, `tests/diagram_test.cpp`.

**Готово, когда:**
- синтетические станции (промежуточная, узловая, тупиковая, с горкой)
  разложены без пересечений, которых не требует топология, I/II
  посередине;
- Краснодар-1 на Кубани разложен без ручных правок: каждая стрелка и путь
  на месте, оба настоящих пересечения сохранены, не больше 8 лишних
  пересечений (столько у прототипа) — затем меньше, по мере того как
  улучшается проход по пересечениям; в пределах 151 × 33 клеток; быстрее
  200 мс;
- правка (путь вверх, стрелка вдоль) переживает пересборку; о правке на
  удалённом объекте сообщается;
- у выреза парка есть заглушки к соседям;
- каждая станция Кубани и Успенска раскладывается без ошибки (подсчитано);
- подписи: на Краснодаре-1 целиком при 1920 × 1080 и на каждом его парке
  никакие две подписи не налезают (подсчёт построителя), номера путей и
  литеры светофоров не мельче 13 px при масштабе 100 %.

**Состояние (2026-12-18).** Построено, ещё не выпущено.

- *Что есть.* `signalling/derive_stations.cpp` (своя цель
  `openrts_signalling_derive`, чтобы `openrts_signalling` не тянул
  simulation и formats): станции, их пути, платформы и парки из меток путей,
  платформ и путей `.rtsdb`; римский главный путь сливается с арабским
  двойником (I = 1, если у них 60 % общей длины от более короткого).
  `diagram/src/{slice,rows,columns,crossings,labels,edits,build,write}.cpp`
  с `include/openrts/diagram/builder.hpp`; `openrts-signalling`
  (`--stations`, `--layout`, `--all`, `--png`, `--png-folder`, `--parks`,
  `--json`, `--edits`); тесты в `tests/diagram_builder_test.cpp`
  (`openrts.diagram_builder`, `openrts.content.diagram_builder`).
- *Вся станция — обзор.* Её подписи прячутся по масштабу, как на листе 46
  АРМ; вид парка показывает все. Место под подписи оставлено только там, где
  их берёт вид парка (пути парка и горловины рядом с ним, в масштабе парка:
  половина опорного места), а на станции без парков — везде. Номер пути
  всегда помещается на своём куске.
- *Схема для пульта* (`BuildOptions`, `console_spacing`; с части 3 этапа
  1). Обзор упаковывает станцию для картинки; на пульте её огни и подписи
  наезжали друг на друга. Если задана единица, построитель раскладывает
  станцию для пульта: столбцы через `xscale`, ряды через `yscale` единиц
  (1,5 и 2,2), так что огонь и буква малы рядом с интервалами пути, как
  на нарисованном вручную пульте; у каждой подписи (головка и имя
  светофора, номер стрелки, номер пути) есть место при этой единице и при
  любой большей; в полосе между двумя рядами подписи верхнего ряда и
  нижнего стоят одна над другой; имя соседа стоит над его перегонным
  концом, от края внутрь, и ширины не занимает. Схема несёт `scale:
  [xscale, yscale, unit]`; `diagram::draw` принимает
  `DrawOptions::xscale` (единица задаёт размер знаков, столбцы — через
  `xscale` единиц; разрыв у стрелки сохраняет размер на экране).
  Посмотреть: `openrts-signalling --console`. Найдено по пути: порядок в
  ряду, который противоречил куску пути (два хода в одну стрелку на её
  ряду), отбрасывался только после места для подписей между концами
  этого куска; теперь он не задаётся.
- *Ряды.* Ось станции решается так, что каждый кусок — пружина, тем жёстче,
  чем он короче: где длины петли не сходятся (треугольник, обход), тянутся
  длинные куски, и ни один короткий не разворачивается против своего хода.
  Единицы, к которым ведут две ветви стрелки, лежат на разных рядах; четыре
  стрелки перекрёстного перевода занимают по два ряда с каждой стороны, и его
  линии пересекаются крестом (перекрёстный перевод с 2026-12-20 — один
  знак, ниже); ветвь, уходящая со стрелки прямо, держит одну клетку прямо.
- *«Готово, когда» по пунктам:*
  - синтетические станции (промежуточная, узловая, тупиковая, горочная
    лестница, два парка): ни лишних пересечений, ни плохих стрелок, ни
    наложений подписей, I ниже II посередине — выполнено;
  - Краснодар-1 без ручных правок: 146/146 стрелок, 78/78 путей, 143/143
    светофора, оба настоящих пересечения сохранены, плохих стрелок нет,
    80 мс — выполнено; 12 лишних пересечений (цель 8) и 161 × 34 клетки
    (цель 151 × 33) — не выполнено. Все 12 в одной горловине, где сходятся
    парки: съезды через 8–15 рядов;
  - правка переживает пересборку (путь 3 на ряд вниз, стрелка на две колонки
    вдоль, станция с новым путём со стрелкой); о правке удалённого объекта
    сообщается, и она ничего не меняет — выполнено;
  - у выреза парка есть обрубки к соседям, имена наружу — выполнено;
  - каждая станция Кубани (14) и Успенска (24 разложены, 14 мест без своих
    путей: блок-посты, границы) раскладывается без ошибки, самая медленная
    быстрее 120 мс — выполнено. На Кубани нет плохих стрелок ни на одной станции; на
    Успенске их осталось 8 (было 51): четыре стрелки, у которых обе ветви идут
    по их ряду, а соседние ряды заняты; два пути, которые уходят со стрелки
    сразу на другой ряд; перевод из трёх стрелок; сброшенная чистая
    диагональ;
  - подписи: на каждом из четырёх парков Краснодара-1 нет наложений, нет
    подписей на лампах, нет имён соседей поперёк путей; шрифты 14,3/13,4 px —
    выполнено. Вся станция на 1920 × 1080 теперь обзор (эта цель снята).
- *Успенская.* 267 × 32, из 20 настоящих пересечений сохранены 4, лишних 72:
  та же причина, что в горловине Краснодара-1. В 69 из 72 участвует съезд
  через два ряда и больше, в 62 — съезд длиной 20–60 м через 7–14 рядов:
  стрелки одной горловины стоят на рядах путей, куда ведут их корни, далеко
  друг от друга. Собственные 20 настоящих пересечений станции добавляют:
  путь, который с одного конца выше парка, а с другого ниже, получает один
  ряд. Дальше: делить единицу там, где она на месте пересекает другие, или
  давать стрелкам стрелочной улицы ряды между.
- *Файл правок* (`signalling.json5` маршрута или свой у диспетчера; по
  имени, никогда по координатам):
  - `track:N` с `row` (± ряды) или `label` (его текст);
  - `switch:N` с `column` (± колонки) и `place: "tile_x,tile_z,uid"`, чтобы
    найти стрелку после смены номера;
  - `signal:ИМЯ` с `hide`;
  - `exit:СОСЕД` с `label` (текст соседа);
  - `section:ИМЯ` с `label`: секция построителя переименована (несколько в
    одно имя — одна секция, «37-43СП»). Имена построителя: «NП» — путь,
    «nСП» — стрелка, «<входной>П» — кусок у выхода, «К<tdb>» — остальное.
    Маршруты берут имена со схемы; своего списка у них нет.
- *Что нужно этапу 1, чтобы показывать эти схемы с поездами игроков.*
  Секции централизации связываются с кусками схемы через
  `LayoutSource.pieces` (узел TDB и его from–to); тот же ключ даёт занятость
  (узел TDB и смещение поезда → кусок). Стрелки — через
  `LayoutSource.switches` (junction и место), светофоры — через их объекты
  TDB; `write_layout` пишет всё это в JSON5. Один источник имён: образцы
  построителя, переименованные файлом правок; этап 1 оставляет образцы и
  делит секции у светофоров и предельных столбиков, поэтому куски схемы
  берут секции из централизации (её состояние, часть 1).
  Где строить: на сервере при старте линии (0,1 с на Краснодар-1) с
  рассылкой пультам, или заранее файлами. Файл правок автора на каждый
  маршрут.
- *В плане (пользователь, 2026-12-22; без сроков):* пульт записывает
  построенную схему каждой станции в отдельный файл, чтобы посмотреть одну
  станцию отдельно и поправить её вручную (через файл правок выше, чтобы
  поздние исправления построителя до неё всё равно доходили). Сначала —
  общий алгоритм: раскладку станции чиним в нём, а не руками.

**Состояние (2026-12-20): перекрёстные переводы, линии целиком.** По
картинкам тестеров с Успенска: на Усть-Богородске перекрёстный
стрелочный перевод (англичанка, стрелка 11 у М9) нарисован двумя
штрихами сразу, короткий путь у 27 висит ни к чему не присоединённым,
пути 13–26–34 и линия к М12/22 пересекаются без стрелки; на
Успенской-Новой два перекрёстных перевода не прочитаны, их линии
перекрещиваются по всей горловине.

- *Причины.* (1) Линия обрывалась там, где между перекрёстным переводом
  и стрелкой, минусом которой он идёт, стоит кусок чуть короче тела
  (140 м) (Усть-Богородск: 139 м от перевода до стрелки 11, 133 м по
  пути к М12): обход, который соединяет тела на одной линии,
  останавливается на 160 м, а 21 м перевода и кусок дали 160,4 м. Без
  своего ряда кусок брал ряд, который геометрия находила ближайшим, —
  поверх путей 15 и 19; стрелка 11 брала ряд верхней линии, и обе её
  ветви уходили вниз сразу — те два штриха, — а кусок у перевода
  выглядел неприсоединённым; линию к М12 обход уводил на ряд пути 20А, и
  её длинная диагональ пересекала путь 13. (2) Тело, которое дальше
  уходит в сторону (к перегону), не присоединялось к линии, в продолжение
  которой начинается: его отступ мерился только на дальнем конце; линия
  путей 7 и 9 распадалась на три ряда, и две линии второго перевода
  менялись ролями. (3) Четыре стрелки перевода двигал проход, итог
  которого зависел от порядка, в котором он их встречал.
- *Исправление (общее, без названий станций).* Кусок от 40 м, который
  всю длину держится в пределах 2,5 м от линии тела, входит в его
  единицу, и обходы идут дальше от него; тело присоединяется к линии, в
  продолжение которой начинается, если его первые 60 м держатся в
  пределах 3 м от неё. Перекрёстный перевод находится по геометрии:
  четыре стрелки, ветви которых (куски до 45 м) ведут к двум напротив,
  два противоположных куска пересекаются на месте, и эти два идут прямо
  от корней всех четырёх стрелок (у перекрёстного съезда пересекаются
  отклонения — это не перевод). Его прямая линия — сквозной кусок вдоль
  путей вокруг, и через перевод она должна быть одной единицей; иначе (и
  для любого другого перевода) его стрелки идут по геометрии, две с
  каждой стороны на разных рядах. Знак: две стрелки прямой линии на ряду
  её единицы, стрелки пересекающей линии — на ряд выше с того конца,
  откуда она приходит сверху, и на ряд ниже с другого, две стрелки
  каждого конца в одной колонке, концы через две колонки; крест
  пересекающей линии проходит ряд прямой без порядка на нём. Единица
  рядом с переводом оставляет свободный ряд между собой и прямой линией
  (порядок рядов с зазором 2), поэтому у переводов цепочкой (одна
  диагональ через два перевода, Успенская-Новая) связывающие их стрелки
  стоят на ряду между.
- *Сторонность стрелок.* Построитель никогда не брал сторонность
  стрелочного перевода: ряды и стороны идут от геометрии, от того, как
  лежат пути. Ни одной станции она не понадобилась.
- *Счёт* (все установленные маршруты, каждая станция так, как её
  получает пульт; лишние — нарисованные пересечения, которые не глухое
  пересечение и не центр перевода; наложения — куски друг на друге;
  плохие — стрелки, ветви которых не расходятся):

  | Маршрут | лишние до | после | наложения до | после | плохие до | после |
  |---|---|---|---|---|---|---|
  | Chernyshevsk_RTS | 83 | 23 | 81 | 20 | 4 | 5 |
  | DZHD | 0 | 0 | 0 | 0 | 0 | 0 |
  | Kievskij_hod_RTS | 280 | 85 | 150 | 57 | 9 | 5 |
  | Kuban_RTS | 24 | 5 | 1 | 1 | 0 | 0 |
  | Lviv, Malohitovka | 0 | 0 | 0 | 0 | 0 | 0 |
  | Novokuznetsk | 79 | 28 | 104 | 29 | 7 | 1 |
  | Pavlovsk_RTS | 65 | 36 | 65 | 37 | 5 | 1 |
  | Stepy_Priazovya | 30 | 4 | 16 | 12 | 1 | 0 |
  | TestRoute_RTS | 0 | 0 | 6 | 6 | 0 | 0 |
  | Uspensk_RTS | 108 | 5 | 57 | 11 | 8 | 1 |
  | все | 669 | 186 | 480 | 173 | 34 | 13 |

  Усть-Богородск: лишних 1 → 0, наложений 11 → 1, плохих 2 → 0;
  Успенская-Новая 8 → 0, 2 → 0; Успенская 70 → 3;
  Новокузнецк-Восточный 26 → 11; Краснодар-1 13 → 0 (за 44 ряда, было
  34). Лучше 68 станций, хуже хоть в одном счёте 11, большей частью на
  одно-три; больше всего — ИВЦЖТ на Павловске (лишних 7 → 16: парк из
  длинных соединительных путей, где вытяжки стрелочных улиц 40–100 м
  теперь входят в линии своих путей).
- *Не изменилось.* Номера стрелок (по их месту вдоль станции), имена
  секций, а значит маршруты: хеш инфраструктуры тот же, серверы и пульты
  обновлять вместе не нужно. Пульт рисует схемы, которые шлёт его
  сервер, поэтому станция выглядит по-новому, как только обновлён
  сервер.
- *Проверки.* `openrts.diagram_builder`: синтетический перекрёстный
  перевод, уложенный так, как его кладёт автор (четыре стрелки, четыре
  куска около 21 м, прямая линия дальше через кусок 129,5 м до стрелки,
  минусом которой он идёт), нарисован одним знаком в обзоре и в схеме
  пульта: стрелки прямой на одном ряду, пересекающей — на ряд ниже и
  выше, две стрелки каждого конца в одной колонке; кусок за ним прямой и
  присоединён обоими концами; его центр — единственное пересечение;
  ничего ни на чём (без прохода по переводам тест падает: два лишних
  пересечения, наложение). `openrts.content.diagram_builder`:
  Краснодар-1 — не больше 4 лишних пересечений (было 14), 46 рядов (было
  35), 150 колонок (было 170).
- *Места, которые не станции* (вывод станций, по картинке тестера с
  Чернышевска: «Снятая К/С Лопухи», отметка автора на перегоне, стала
  станцией со своими двумя перегонами). Место с путями, но без единой
  стрелки в его области — не станция: остановочный пункт или отметка на
  перегоне; области раскладываются заново без него, и его соседи
  сходятся. Ушли: на Чернышевске «Снятая К/С Лопухи» (мест 72 → 71), на
  Павловске «Ильичёвск-I (парк Авиагородок)» и «Ильичёвск-II (парк
  Взлётная)» (44 → 42), на Stepy_Priazovya 21 остановочный пункт «З.П.»
  и «Лугова[1520]» (73 → 51); списки остальных маршрутов прежние.
  Инфраструктура этих трёх маршрутов с этим меняется (и её хеш): их
  серверы и пульты обновляются вместе. `openrts.content.diagram_builder`
  проверяет Чернышевск: «Снятой К/С Лопухи» нет, у каждого места с путями
  есть стрелка.
- *Осталось.* Простое глухое пересечение по-прежнему рисуется, как лежат
  его линии. На Власово короткий штрих съезда между I и II лежит на
  головке маневрового М4 (подписи сторонятся подписей и ламп, но не
  кусков пути). Имена, которые — парки и подъездные пути одной станции
  («Нижневолжск (Порт)», «… ППЖТ.2», «… ЭЧ», «… ППЖТ1» рядом с
  «Нижневолжском»; их области сходятся без входного между ними), всё ещё
  отдельные места: как парки одной станции они дают одинаковые номера
  путей (1 и 2 у ЭЧ, 40–49 у порта), и сначала нужно решить имена
  секций. (Путевые посты — в следующем блоке.)

**Состояние (2026-12-20, позже): путевые посты, перегоны, окно станции.**
По заявкам тестеров 2026-12-20-4 и -5 и по более новому Успенску,
который прислал тестер (только его база пути; проверена во временной
копии, никуда не поставляется).

- *Путевые посты* (блокпосты). Место с именем «… пост N км» («Путевой
  пост 1009 км» на платформе или метке; «ПОСТ 1009 КМ» в базе маршрута —
  тот же пост, одно место под обоими написаниями) без своих путей —
  путевой пост. Его область начинается у стрелок в пределах 250 м от его
  метки (метка часто стоит на отдельном огрызке пути или за светофором
  поста) и кончается в каждую сторону у первого поездного светофора любого
  вида — его собственных. Пост делит свой перегон на два, у каждого свои
  пути и блокировка; это место линии, как станция (список мест, место ДСП,
  автоматика). Пост без стрелки в области — не место. Успенск: было 1
  («ПОСТ 912 КМ», из базы маршрута, без стрелки); стало 6 — путевые посты
  1024, 1009, 955, 947, 912 и 890 км, у каждого своя стрелка и 3
  светофора. Вместо «Усть-Богородск — Красная Горка» теперь
  «Усть-Богородск — Путевой пост 1009 км» (I, II) и «Путевой пост 1009 км
  — Красная Горка» (I); перегонов от станции к ней же (Усть-Богородск,
  Красная Горка, Курганниково, Разъезд Луково, Лесногорск, Песчаная Балка)
  больше нет: каждая из этих станций отдала ровно одну стрелку — стрелку
  поста на перегоне, ни одной своей. На других маршрутах таких имён нет.
  Модель расписания и замечания тренажёра считают пост проходным, без
  остановок: нет «нет пути с номером» (это было единственное серьёзное
  замечание на Успенске), «нет платформы», «ни один поезд не заходит».
- *Имена путей перегона.* I и II двухпутного перегона — по направлению
  его проходных светофоров, иначе по входным на концах; конец, где входные
  всех путей смотрят в одну сторону (IН и IIН поста), ничего не решает,
  если другой конец их различает; иначе — по номеру пути в именах его
  светофоров («IН», «IIЧ», «8-II»: нечётный идёт в нечётную сторону). Два
  перегона с путями I и III стали I и II: Успенск «Путевой пост 955 — 947
  км» (было «Курганниково — Разъезд Луково») и Чернышевск «Бахметьево-2 —
  Совхозная».
- *Парк без станции — не перегон* (2026-12-20-4, «Перегон Успенская —
  Успенская»; повторено на пути тестера: новый парк в 6–11 км за
  последним путём Успенской, ни метка, ни путь базы маршрута его не
  называют; его 23 стрелки ушли ближайшей станции, а пути между ними стали
  перегоном из 33 «путей», который пульт выбрал перегоном станции).
  Цепочка блок-участков без своего поездного светофора от стрелки вне всех
  областей обратно к станции этой стрелки или к другой такой стрелке — не
  перегон (цепочка к другой станции или к концу линии остаётся: линия с
  примыканием на перегоне). А два перегона станции на её пульте — в каждую
  сторону сначала перегон к другому месту, потом к концу линии; затем — с
  большим числом путей. На пути тестера у Успенской
  теперь «Успенская-II — Успенская» и «Успенская — Путевой пост 1024 км»;
  на нашем слева тоже Успенская-II (был конец линии), у Калуги-2,
  Березовского, Козелкино, Брянска-Льговского, Синезёрок и других на
  Киевском ходу — соседи (были перегоны к самим себе), у Междуреченска —
  «Карай», у Нижневолжска — «Агрогородок» и «Лошкарёв».
- *Нет перегона от места к нему же* — ни по какому правилу (найдено в
  итогах путевых постов: новый «Сухиничи-Главные — Сухиничи-Главные» на Киевском
  ходу). На Киевском ходу таких было 24, в Чернышевске 3, в Новокузнецке
  2, в Павловске 1: каждый — цепочка блок-участков от пути станции до
  стрелок вне всех областей (съезд на двухпутном перегоне, примыкание, у
  которого в маршруте нет места), отданных той же станции. Три правила:
  такая стрелка достаётся станции, чья область ближе всех по пути (раньше
  — первой станции, у которой есть хоть часть соседнего куска: кусок в
  15 км с областью Синезёрок на дальнем конце отдавал Синезёркам стрелку
  на ближнем); цепочка в такие стрелки продолжается сквозь них по прямому
  ходу, если она или цепочка за ними вела бы обратно к станции, которой
  они отданы, и у обеих есть свои поездные светофоры («Ямполь — Ямполь»,
  3 блок-участка до съезда в 3,6 км, и «Неплюево — Ямполь», ещё 4, — это
  «Неплюево — Ямполь» по 7 на путь; на Киевском ходу так соединены 34
  цепочки, в Чернышевске 3); а цепочка, которая всё ещё возвращается к
  своему месту через такие стрелки с одного конца, ведёт там на пультах к
  концу линии, а с обоих концов или ни с одного — не перегон (2 на
  Киевском ходу, 1 в Павловске: ИВЦЖТ). Двухпутная линия Киевского хода
  теперь целая от станции до станции (Навля — Холмечи по 18 блок-участков
  на путь, Холмечи — Суземка 13, Зернове — Хутор-Михайловский 19 и 18,
  Березовский — Козелкино 16, Брянск-Льговский — Синезёрки 12), справа у
  Брянска-Орловского «Брянск-Льговский» (был «Полпинская»), у
  Брянска-Льговского «Синезёрки» (был «Свень»); в Чернышевске целые
  Лесной Посёлок — Агрогородок — Нижневолжск; в Новокузнецке цепочки
  Мысков и Кийзака ведут к концу линии.
- *Входного нет в данных маршрута* (картинка тестера с Разъездом 997 км:
  в его базе пути там нет «Ч», «Н2», «Н3»; область шла по перегону до «Н»
  Преображенской, смотрящего от неё, и перегона «Разъезд 997 км —
  Преображенская» не стало). Область кончается и у проходного светофора,
  смотрящего на станцию, если следующий дальше входной или проходной,
  смотрящий так же, — проходной (перегонный) и стрелок между ними нет;
  один проходной в горловине с входным станции за ним проходится, как
  раньше. На пути тестера оба перегона Разъезда 997 км вернулись (I, 5
  блок-участков до Преображенской). Условие о стрелках появилось при
  проверке итогов путевых постов: без него правило останавливало области и у
  светофоров, которым файлы маршрута дают функцию проходного, внутри
  станций и парков (Сухиничи-Главные на Киевском ходу: безымянный перед
  депо, стрелки депо потом ушли обратно станции и дали «Сухиничи-Главные
  — Сухиничи-Главные»; узкоколейка Чернышевска: безымянные перед разъездом
  между Узкоколейной и Озёрным, два пути которого стали парком без
  станции, и перегона «[УЖД] Узкоколейная — [УЖД] Озёрное» не стало;
  повторители «ПН», «ПЧ» на Совхозной, Озёрной, в Навле). Этот перегон
  настоящий: пути и платформы обоих мест, а между ними несколько км
  однопутки с проходными светофорами и безымянный разъезд в 436 м (два
  куска базы пути между одними и теми же двумя стрелками); он вернулся
  (I, III: направления там не задаёт ни один светофор). С условием
  правило останавливается только там, где дальше идёт простая линия;
  Сухиничи-Главные, Узкоколейная, Озёрное и Немцово в Павловске — как до
  правила, а Разъезд 997 км сохраняет оба перегона.
- *Его путь против нашего* (только для проверки): его тренажёр считает 27
  станций, 840 стрелок, 967 светофоров; наш с его двумя файлами — 32 места
  (с 6 постами), 840 стрелок, 971 светофор, 52 замечания (1 серьёзное).
  Его платформы — «Путевой пост 948 км», «911 км», «Разъезд 929 км», где у
  нас и в нашей базе маршрута 947, 912, «Разъезд 928 км»: наша база
  маршрута на его пути оставляет «ПОСТ 912 КМ» и «РАЗЪЕЗД 928 КМ»
  отдельными местами. Пришли только его база пути и её индекс; файлы мира
  у него могут отличаться от наших.
- *Окно станции* (2026-12-20-4, вторая половина). Клетки перегонов под
  схемой берут сколько им нужно, но так, чтобы схеме оставалось 55 %
  места (не меньше 220 px, если окно это позволяет); остальное
  прокручивается в своей рамке; две клетки встают одна под другой, если не
  помещаются рядом (раньше рисовались друг на друге), а клетка шире окна
  прокручивается вбок. «Перегоны: свернуть» на панели инструментов
  сворачивает их в одну строку (имя каждого перегона, имя каждого пути,
  лампа контроля и направление, а пока смена ждёт — слова),
  «Перегоны: развернуть» возвращает; выбор хранится в файле расстановки
  окон, а просьба о согласии к станции разворачивает их. При 1280×720
  свёрнутые клетки отдают схеме всю панель.
- *Хеш инфраструктуры.* Меняется на Успенске (посты, имена, стороны),
  Чернышевске, Киевском ходу, Новокузнецке и Павловске (стороны, цепочки
  парков, области); вместе с местами, которые не станции (выше), ещё
  Степи Приазовья. Кубань, ДЖД и TestRoute — как были. Серверы и пульты
  этих маршрутов обновляются вместе. Исправления по итогам путевых постов
  ещё раз меняют Чернышевск, Киевский ход, Новокузнецк и Павловск;
  Успенск, Степи, Кубань, ДЖД и TestRoute сохраняют хеш той сборки.
- *Проверки.* `openrts.content.signalling_route`: на Успенске шесть
  путевых постов, у каждого одна стрелка, три поездных светофора и перегон
  с каждой стороны; нет перегона от станции к ней же; каждый двухпутный
  перегон — I и II; «Усть-Богородск — Путевой пост 1009 км» — два пути,
  «Путевой пост 1009 км — Красная Горка» — один; и каждый установленный
  маршрут строится без перегона от места к нему же. `openrts-signalling
  --stretches` печатает места, перегоны и хеш линии и сколько цепочек
  соединено или оставлено, `--near «текст»` — стрелки и светофоры у
  метки.

**Состояние (2026-12-20, третий заход): горловины, треугольник, съезды,
надписи, парки.** По замечаниям тестеров на Успенске (Озёрное-I,
Лесногорск, Усть-Богородск, Власово) и решению разработчика о
Нижневолжске. До и после: каждая станция каждого установленного
маршрута разложена с разрядкой пульта.

- *Светофоры у своих горловин* («маршрутные и выходные съезжают в
  сторону центра»). Лишняя длина тела пути уходит в его средний кусок;
  куски к его концам рисуются короткими, как соединители, и выходной или
  маршрутный светофор стоит рядом со стрелкой, которую он ограждает
  (Озёрное-I: НI у стрелки 8, Н2 у 12; Лесногорск: ЧI у 11, НМI у 38), а не
  ближе к середине пути. Выход на перегон остаётся на ряду, куда ведёт его
  стрелочная улица (у Озёрного-I на Озёрное-II — по пути I).
- *Треугольник — треугольник* (Озёрное-I, пути 27, 27А, 27Б, 27В). Где
  куски по кругу не могут все согласиться о своём направлении вдоль
  станции, круг рвётся там, где согласия меньше всего: стрелки, чей
  корень лежит вдоль станции, связываются первыми, поперёк (вершина
  треугольника, его хвост) — последними. Ветви вершины расходятся вдоль
  станции, по одной в каждую сторону, вершина стоит между двумя стрелками
  треугольника на линии, на своём ряду; хвост уходит прямо. Номера
  стрелок считаются по направлению простого порядка (куски по порядку, как
  раньше): при новом порядке и для них заново пронумеровались бы 1 станция
  Кубани, 3 Успенска (у Успенской-II 66 стрелок из 71) и несколько на
  Киевском ходу (у Балабанова все 26), и хеши этих маршрутов поменялись
  бы. Треугольник Озёрного-I: стрелки основания 11 и 13, вершина 15.
- *Перекрёстные съезды по своему X* (Усть-Богородск 27/29/31/33,
  17/19/21/23: короткие «скобки» у пути 5). Две кривые перекрёстного
  стрелочного перевода рисуются по его X и встречаются в центре, а не
  прямыми кусками рядом с разрывами на обоих концах; их встреча — не
  наложение.
- *Длина тупика.* Тупик, кончающийся упором, рисуется не короче своей
  длины / 90 м столбцов (от 1 до 5): тупик стрелки 37 в 228 м у
  Усть-Богородска был в один столбец и висел у стрелки.
- *Надписи не на линиях путей* (Власово: голова светофора на съезде
  2-4). Раздвинутая схема пульта даёт каждой диагонали пути место в её
  полосе, по половине полосы, как надписям; надпись стоит до диагонали
  или после, не на ней. Это место кладётся после решения остального:
  круг, который оно создаёт, роняет одно из его же ограничений, никогда —
  пути или ряда. По всем маршрутам: надписей на линии пути 1959 → 113
  (счёт пульта по всей станции на 1920×1080); с начала этого захода
  надписей друг на друге 39 → 19, кусков друг на друге 173 → 126; столбцов
  примерно на 8 % больше.
  `count_labels` считает надписи на линии пути (`on_tracks`),
  `openrts-signalling` печатает это число.
- *Парки под именем станции* (решение разработчика, 2026-12-20). Место,
  названное как другое место плюс приставка после пробела или в скобках,
  чья область сходится с областью того места (или другого такого его
  парка) без входного светофора между ними, — парк той станции:
  «Нижневолжск (Порт)», «Нижневолжск ЭЧ», «Нижневолжск ППЖТ.2» и
  «Нижневолжск ППЖТ1» — парки Нижневолжска. Короткое имя парка —
  приставка без скобок («Порт», «ЭЧ», «ППЖТ.2»; первая строчная буква
  становится заглавной: «депо» → «Депо»). Его пути получают это имя перед
  номером («Порт 40», участок «Порт 40П»): свои пути станции сохраняют
  простые номера, и имена участков не совпадают. Прежнее имя парка
  по-прежнему находит его станцию. Дефис соединяет имя, а не парк:
  Краснодар-1 и Краснодар-2, Москва-Пасс-Киевская и Москва-Сорт-Киевская,
  Успенская и Успенская-II, Михаиловское-Депо, Сеченово-МВПС, Околицы-ПМС
  остаются отдельными станциями; так же место со своими главными путями
  («ИВЦЖТ МТБ» на Павловске с II и III, «Просяна Iм.Приклонського В.В.» в
  Степях с I), а имена, различающиеся только написанием («Каспийск -
  Грузовой» и «Каспийск-Грузовой», «Абагуровский» и «рзд.
  Абагуровский»), этим правилом не соединяются. Из 136 соприкасающихся
  пар соединились 32 места:
  - Чернышевск (66 → 52 мест): Нижневолжск (Порт, ЭЧ, ППЖТ.2, ППЖТ1),
    Михаиловское (ППЖТ), Порт-Михаиловское (ПОРТ), Прибрежная и Береговая
    (Элеватор), Староволжский (Депо, Пивзавод), Покровка (ДРСУ),
    Тимасовская (ГРЕС), Зеленогорск (ПМС), Чернышевск (Пищекомбинат).
  - Новокузнецк (52 → 48): Мыски (Карьер, Склад, Элеватор), Калтан (ГРЭС).
  - Павловск (42 → 33): Павловск-I (ТЧэ, ТЭЦ, ВЧДэ, ЭЧ), Ильичёвск-I
    (ПМС-37), Коромыслово (ДМВ), Околицы (ТЧэ), Новоданилово (В/Ч 65440),
    Немцово (В/Ч 38765).
  - Степи Приазовья (46 → 41): Просяна (Багаття), Успенская
    (Гос.Граница), Зернове (Елеватор), Вишнева (ВРЗ), Iловайськ (РПЧ-21).
  - Киевский ход, Кубань, Успенск, ДЖД, TestRoute: ни одного.
  Схема соединённой станции больше: Нижневолжск 227×45 → 322×61 клеток и
  40 лишних пересечений (было 15), Павловск-I 91×18 → 176×25; каждый парк
  показывает свой вид парка.
- *11 станций, которые испортил прошлый заход.* Против схем до первого
  захода: ИВЦЖТ лишних пересечений 7 → 6, наложений 12 → 2 (в начале этого
  захода было 16 и 15); Сухиничи-Главные 59 → 17 и 43 → 7; Тимасовская
  21 → 5 и 19 → 2; у Ямполя, Данилова, Промышленной наложений не осталось.
  Ещё хуже, чем тогда: БЖРК - (наложений 6 → 9), Краснодарская (лишних
  2 → 3), Сеченово-МВПС (лишних 0 → 3), Брянск-Восточный (лишних 0 → 1) и
  плохая стрелка (оба пути уходят из неё в одну сторону) у Промышленной,
  Тимасовской, Данилова, Сухиничей-Главных (2). Круг, о котором
  направление не договаривается, теперь оставляет плохую стрелку у
  Успенской-II, Бекасова-1 (2), Брянска-Орловского, ИВЦЖТ и Ильичёвска-I —
  у каждой при этом меньше лишних пересечений или наложений, чем при
  прежнем порядке.
- *Хеш инфраструктуры.* Меняется на Чернышевске, Новокузнецке,
  Павловске и Степях Приазовья (парки); их серверы и пульты обновляются
  вместе. Кубань, Киевский ход, Успенск, ДЖД и TestRoute сохраняют хеш:
  изменения рисунка не трогают имена и номера.
- *Проверки.* `openrts.content.diagram_builder`: НI и Н2 Озёрного-I не
  дальше 4 столбцов от стрелок 8 и 12, ЧI и НМI Лесногорска — от 11 и 38;
  треугольник Озёрного-I — треугольник (15 между 11 и 13, не на их ряду),
  без лишних пересечений и плохих стрелок; Усть-Богородск без лишних
  пересечений и плохих стрелок; у Власова ни одной надписи на линии пути
  или на другой надписи; на Успенске не больше одной надписи из 50 на
  линии пути. `openrts.content.signalling_route`: на каждом маршруте
  имена участков каждой станции и каждый ключ участка — по одному разу;
  четыре парка Нижневолжска, пути порта «Порт N», участок «Порт NП», имя
  парка находит станцию; Краснодар-1/2, Москва-Пасс/Сорт-Киевская,
  Успенская и Успенская-II — по-прежнему две станции каждая.

**Состояние (2026-12-21): пульты Кубани.** Что тестеры нашли на пультах
Кубани; меняется только рисунок: имена, номера и хеш инфраструктуры на
всех маршрутах прежние.

- *Ведмидивка: путь 12 нарисован через 34–28 без стрелки.* Плюс стрелки
  28 идёт 120 м к минусу 34, на нём маневровый М20; минус 28 через 32
  ведёт к пути 12. Светофор на этом соединении стоял на ряду 28 (ближний
  конец прогона), поэтому плюс 28 рисовался прямо рядом с минусом, а тот
  сразу поворачивал вверх на ряд пути 12, и плюс поднимался к 34 через
  этот ряд. Теперь светофор на соединении, которое обязано уйти от обеих
  своих стрелок наклонно (у каждой другая ветвь держит ряд или идёт в ту
  же сторону к ближнему ряду), при двух рядах между ними и больше, стоит
  на ряду посередине (`rows.cpp`, place_free_nodes), а ветви стрелок за
  ним направляются по дальнему концу прогона (choose_drawing).
  Ведмидивка: лишних пересечений 1 → 0; другие станции ни на одном
  маршруте не изменились.
- *Староминская-Тимашевская: огромные 47СП, 49СП, 53СП, длинные 11Д–13Д.*
  47, 49 и 53 стоят в пределах 90 м на линии от 1Д; минус 49 — это 13Д,
  800 м к дальней стороне треугольника (11Д, 12Д, 13Д — тот треугольник,
  что тестеры видят в игре). У 49 кончается только тело 13Д, поэтому 49
  уходила на ряд 13Д на двадцать рядов вниз, и линия 47–49–53 становилась
  «V» из двух диагоналей по 19 рядов. Теперь стрелка на ряду пути своего
  минуса, у которой корень и плюс оба ведут к стрелкам на одном ряду в
  двух рядах и дальше, стоит на их линии (`rows.cpp`); 13Д — одна длинная
  диагональ (на месте это крайний путь, дальняя сторона треугольника).
  На других маршрутах то же правило сузило несколько станций (Прокопьевск
  106 → 89, Новокузнецк-Пассажирский 120 → 112 столбцов) и расширило две
  на столбец; ни один счёт не ухудшился. Затем тестеры увидели, что 2Д
  пересекает пути от 49 и 53, хотя глухого пересечения там нет: 2Д — другая
  ветвь 47, уходящая с линии в ту же сторону, и на месте она отходит
  первой и лежит рядом с линией, а ветви 49 и 53 — за ней; при линии на
  ряду 47 ряд 2Д оказывался между линией и этими ветвями. Теперь, если
  стрелка со стороны корня (47) уходит с линии и другой ветвью в ту же
  сторону на ряд между, эта стрелка встаёт на ряд своего пути (ряд 2Д, путь
  идёт от неё прямо), а линия — за ним: на ряд ближней ветви стрелки со
  стороны плюса, если до него не больше двух рядов (у 53 — к 59, так одна
  её ветвь уходит прямо), иначе на следующий ряд; стрелка со стороны плюса
  (53) — вместе с линией, если её ветви идут дальше этого ряда. Станция:
  148 → 111 столбцов, наложений 4 → 0, лишних пересечений 2 → 0. Другие
  станции ни на одном маршруте от этого не изменились.
- *Короткие пути: 4 Титаровки, 9 и 10 Староминской-Тимашевской.* Столбцы
  держат порядок вдоль станции только внутри ряда; путь один на своём
  ряду (4 Титаровки над II) или путь, чью первую стрелку отодвигает
  предыдущий путь его ряда (9А перед 9), стягивался до наименьшей длины,
  и его дальняя стрелка вставала раньше горловин других путей (8
  Титаровки в столбце 20, 22 — в 25; на месте 8 на 185 м дальше 22).
  Теперь после окончательного решения (с местом под надписи) идёт проход
  по поездным путям станции (с номером, между двумя стрелками, с выходным
  или маршрутным светофором у каждого конца): стрелка у конца такого
  пути, лежащая глубоко (30 м) внутри стрелок другого такого пути на
  другом ряду, держится между ними, и столбцы решаются снова; затем путь,
  нарисованный между своими светофорами короче 0,6 медианы станции в
  столбцах на метр, рисуется на 0,6 её, и решение повторяется. Оба —
  самые слабые ограничения; новый рисунок остаётся, если его лишние
  пересечения, плохие стрелки и наложения в сумме не хуже первого (счёт
  тот же, каким `build.cpp` выбирает из двух способов рисунка)
  (`columns.cpp`). Титаровка: путь 4 (11–8) 9 → 15 столбцов рядом с 16 у
  I, стрелка 8 за 22; Староминская-Тимашевская: 9П и 10П 3 → 5
  столбцов рядом с 8 у 8П. На всех маршрутах счёты прежние, кроме
  Хутора-Михайловского (лишних 26 → 25, наложений 11 → 12 — сумма лучше);
  станции в целом шире примерно на 2 % (Кубань 941 → 958 столбцов),
  больше всех Брянск-Льговский 148 → 174 и Данилово 70 → 86, чьи пути 6,
  8, 10 теперь по своей длине. Два лишних решения и два лишних подсчёта
  пересечений замедляют построение станции, у самых больших — примерно
  вдвое.
- *Платформы.* Построитель их не рисовал: `Layout::platforms` брались
  только из файла схемы автора, а такого нет ни у одного маршрута, так что
  платформ не было на пультах ни одного маршрута (ни Успенска, ни
  Новокузнецка). Теперь срез несёт платформы станции (метка платформы
  «<станция> п.<путь>», чей отрезок дал станции путь; «о.п.» — не пути), и
  построитель рисует каждую вдоль той прямой линии своего пути, которую
  она покрывает. По какую сторону пути стоит платформа, TDB не говорит
  (флаги PlatformTrItemData отмечают только два её конца): две платформы
  на соседних рядах, перекрывающиеся вдоль станции, считаются одной
  островной и рисуются один раз в полосе между рядами; остальные — рядом
  со своей линией, с той стороны, где вдоль неё не проходит другая линия,
  а если свободны обе или ни одна — с внешней. Кубань: 14 станций с
  платформами на пультах; у Успенска, Новокузнецка и Чернышевска они тоже
  есть.
- *Платформы — полосы, как на табло* (тестеры о первом виде: «платформа
  для карликов» о п.5 Тимашевской-1, надписи «п.6, п.4» — «дичь»).
  Платформа — полоса, заметная сразу: заливка светлее фона (`platform`) и
  светлая обводка (`platform_edge`), не похожие ни на серый путей, ни на
  цвета маршрутов и занятости; островная занимает от 0,2 до 0,8 полосы
  между своими рядами, боковая — от 0,12 до 0,36 полосы рядом со своей
  линией. Полоса никогда не закрывает надпись, светофор или линию
  (тестеры снова: полосы закрыли номера путей I, 4 и 9 и наехали на
  М13): подписи остаются на своих местах, в масштабе, где у подписей
  пульта есть место, а полоса уступает. Боковая полоса, вдоль которой ни
  с одной стороны нет линии, ложится на ту сторону, где её остаётся
  больше; островная может сузиться до 0,3 полосы мимо номера у своей
  линии, чтобы сохранить длину; что всё ещё закрыто — вырезается, куски
  короче 12 px отбрасываются (`clear_platforms`, рамки из
  `count_labels`). Надписей «п.N» нет: имя, где сказаны только станция и путь
  («Тимашевская-1 п.5»), надписи не даёт, номер пути и так стоит у линии;
  собственное имя рисуется внутри полосы, если влезает. Длина была верной:
  п.5 — 310 м из 1062 м пути 5П, нарисована на 1,17 из 4 столбцов 5П, в
  масштабе самого пути. Мала она потому, что короток сам путь 5 (265 м на
  столбец, у IП — 76 м: веер путей 3, 5, 7, 9 между стрелками пути I); это
  длины путей, а не платформы. Рисует их одно место: `diagram::draw` — в
  картинках инструмента, в АРМ и на пульте в игре. Полосы строятся вместе
  со схемой, для своих пультов их строит сервер: новые полосы — с новым
  сервером, их цвета — с новыми клиентами.
- *Краснодар-2: пути I, 3, 5 короче II (пожелание).* Не сделано:
  пожелание (ЧМIС под ЧМ2С, горловины параллельных путей одного парка в
  одном столбце) правилом сдвинуло бы концевые стрелки параллельных путей
  у всех станций ради вида. Здесь это делает правка автора:
  `{object: "switch:48", kind: "column", amount: 2}` ставит 48, НМI и ЧМIС
  в столбцы 50, НМII и ЧМ2С (проверено `openrts-signalling --edits`). Но
  сервер строит схемы без правок: `signalling.json5` из мода маршрута пока
  не читается, так что такая правка доходит только до инструмента.
- *Сервер.* Схемы пультов строит сервер
  (`signalling/route/route_line.cpp`) и рассылает их; пульт рисует то, что
  получил. Новые рисунки и платформы появятся на пультах, когда сервер
  будет запущен с этой сборкой.
- *Проверки.* `openrts.content.diagram_builder` (kuban_consoles): у
  Ведмидивки минус стрелки 28 ведёт к 32, а плюс — к 34, без лишних
  пересечений и плохих стрелок; у Староминской-Тимашевской 49 и 53 на
  одном ряду, 47 не дальше 2 рядов от них, все в пределах 8 столбцов, ни
  один отрезок 2Д не пересекает другую линию, 9П и 10П не короче 0,4 от
  8П, без наложений, плохих стрелок и лишних пересечений, не шире 120
  столбцов; у Титаровки путь 4 (11–8) не короче 0,8 от I (9–12), стрелка 8
  за 22, чистый рисунок; полоса платформы у путей I, II, 4, 5, 7, 9 на
  Тимашевской-1, I, II, 3 на Деревянковке, I, II, IV, 3, 5 на
  Староминской-Тимашевской (прочитанные обратно из файла схемы), каждая
  не уже 0,2 ряда, ни одной с надписью «п.N»; п.5 Тимашевской-1 своей
  длины в масштабе 5П; платформы на пультах 8 станций Кубани и больше, и
  ни на одной из них под полосой нет надписи, светофора или линии.

**Состояние (2026-12-21): примыкание парка на перегоне.** Тестеры: на
пульте Кубани у перегона Краснодар-1 — Краснодар-2 был только путь II, а
на линии пути I и II. Парк путей 31–35, по меткам Краснодара-2, примыкает
к главному пути I в 756 м за «ЧД» Краснодара-1 и в 2,2 км до «Н»
Краснодара-2 (тестеры: примыкание на перегоне; диспетчер может уточнить
это позже). Идя из парка, область Краснодара-2 забирала главный путь I от
примыкания в обе стороны: до этого «ЧД» и до своего «Н» с проходным «1»,
и путь I перегоном не становился.

- *Где кончается область* (`derive_stations`). Обход, пришедший на
  стрелку с ответвления, останавливается на ней, когда её корень и другое
  ответвление оба ведут (дальше через пошёрстные стрелки, не больше 30 км)
  к входному, смотрящему от стрелки — в станцию за ним. Такой путь насквозь
  — линия между входными двух станций, то есть путь перегона. Область
  оставляет себе стрелку и свой парк, а стрелка попадает в
  `line_junctions` станции. Правило не спрашивает, чей это парк. Область
  блок-поста (его стрелки на линии) так не обрезается.
- *Перегон* (`build_route`). Стрелка, у которой корень и одно ответвление
  вне всех областей, а другое ответвление в области станции, — примыкание
  на линии. Она остаётся стрелкой станции своего парка, а цепочки блок-
  участков соединяются через неё по прямой, как через стрелку вне всех
  областей. Часть короче габарита стрелки (50 м) между светофором и такой
  стрелкой — секция стрелки: маневровый «МС» Краснодара-2 в 7 м перед
  стрелкой сохраняет маршруты в парк.
- *Рисунок* (`diagram/src/slice.cpp`). Без главного пути I парк — свой
  отдельный кусок схемы станции. Поставленный рядом в порядке отрезков, он
  оказывался за дальним концом станции, и все стрелки Краснодара-2
  получали другие номера. Кусок с примыканием на линии теперь ставится
  туда, куда его ставит путь: на метры вдоль одного отрезка TDB между его
  разрезом и разрезом станции (иначе — на расстояние в мире вдоль хода
  станции), не ближе 300 м к остальному. Остальные куски ставятся как
  раньше, так что номера других станций не сдвигаются; 43 стрелки
  Краснодара-2 сохраняют свои.
- *Кубань.* «Краснодар-1 — Краснодар-2: I (нечётный, 3 блок-участка) II
  (чётный, 2)»; блок-участки пути I — от «ЧД» до примыкания, от
  примыкания до «1», от «1» до «Н». Краснодар-2: 61 светофор (25 поездных:
  «1» теперь перегона), 94 секции, 4 разреза (два в сторону Краснодара-1
  на главном пути I ушли); Краснодар-1: 254 секции (два ближних блок-
  участка пути I). Хеш инфраструктуры меняется (`4a8d4ec4…` →
  `60d64d57…`): серверам и пультам нужна эта сборка. Другие маршруты не
  меняются: Чернышевск, ДЖД, Киевский ход, Новокузнецк, Павловск, Степи,
  TestRoute и Успенск сохраняют вывод и хеши (Львов и Малохитовка линию не
  строят).
- *Проверки.* `openrts.signalling_route` (`test_park_on_stretch`):
  станции А и Б на двухпутной линии, парк Б примыкает к пути I между «ЧД»
  А и «Н» Б, на пути проходной «1», маневровый «МС» в 7 м перед
  примыканием. В области Б её парк и ни метра главного пути за её «Н»;
  примыкание — единственное в `line_junctions` Б; у Б её 4 стрелки, путь
  31 и «МС» с маршрутом на 31; через примыкание соединена одна цепочка; у
  «А — Б» пути I (3 блок-участка) и II (2). Без правила проверка области и
  обе проверки перегона не проходят.

**Состояние (2026-12-24): пути в масштабе станции.** Построено, ещё не
выпущено. Движенцы на пульте ДСП Краснодара-1 (Кубань): сортировочные пути
19–24, на местности 800–900 м, нарисованы будто в 10–100 м, а
приёмо-отправочные парки выглядят верно. Их пожелание ко всем пультам: «Чтобы не
было каши. Лучше пусть станция не влезает, чем будет каша и какие-то
несуществующие пересечения путей». Меняется только рисунок: имена, номера
и хеш инфраструктуры остаются прежними.

- *Почему короткие.* Столбцы дают каждому куску наименьшую длину (его
  диагонали и столбец-другой горизонтали), спуск тянет каждый кусок к
  ней. Длиннее путь делали только место надписей вдоль него и два
  правила: тупик не короче своей длины / 90 м столбцов (от 1 до 5) и путь
  для поездов (выходной или маршрутный у каждого конца) между своими
  светофорами не короче 0,75 медианы станции в столбцах на метр. У путей
  19–24 поездных светофоров нет (сортировочный парк между двумя
  стрелочными улицами): 1–2,5 столбца на 325–710 м, 0,15–0,38 столбца на
  100 м, рядом с 1,3–1,65 у 9–16 и 2,1–2,3 у главных. Веера тупиков 25–32
  и 41–43 упирались в 5 столбцов; 5, 7 и 9 Тимашевской-1 (1140–1230 м) —
  5 столбцов рядом с 10 у пути 3; I Брюховецкой — 3 столбца на 1160 м.
- *Правило* (`columns.cpp`, после путей для поездов). Каждый
  нумерованный путь между двумя стрелками или стрелкой и концом (не кусок
  до разреза перегона) по своей горизонтали (столбцы между его концами
  без диагоналей и подхода излома там) не короче
  round(масштаб × метры) столбцов: метры — его длина на местности (метры
  его кусков, с третьего захода; по s станции путь под углом к станции
  или уходящий в сторону короче: при таком счёте квартиль Успенской вышла
  3,3 столбца на 100 м, пути её парка — примерно 0,6–0,8 своей длины по
  s, а станция — 368 столбцов в ширину, было 247),
  масштаб — верхняя квартиль столбцов на метр у путей станции от 200 м,
  как они нарисованы к этому месту (обычный масштаб станции), и не меньше
  столбца на 120 м (0,75 от 90 м тупиков). Первый заход брал 0,75 этой
  квартили с округлением вниз: 19–24 Краснодара-1 вышли по 0,92–1,5
  столбца на 100 м рядом с 1,33–1,65 у 9–16, и движенцы попросили «можно
  чуть длиннее».
  Подъездной путь, чей дальний конец лежит за разрезом, остаётся у своей
  стрелки (17–27 Краснодара-2 за «ЧД», как решено 2026-12-22).
  Ограничения самого слабого вида; все остаются, если у рисунка не
  больше лишних пересечений, не больше плохих стрелок и не больше
  наложений, чем раньше, — ни одного из трёх, — и ни одно не
  противоречит другим ограничениям; иначе каждая половина пробуется
  отдельно, не больше шести попыток. Шаг путей для поездов, когда
  откатывается, убирает и свои ограничения, так что позднее решение (с
  правкой, правила) их не возвращает.
  *Третий заход* (все маршруты против v0.77.0, лишние пересечения /
  наложения / плохие стрелки 154/117/17 → 154/114/19; хуже стали
  Сухиничи-Главные, Новокузнецк-Восточный, ИВЦЖТ, Успенская). Правило
  работало в каждом решении, и в быстрых пробах тоже, поэтому рисунок
  ответвлений, порядок надписей вдоль рядов и выбор блоков делались на
  других рисунках, чем у v0.77.0, а то, что добавляли эти шаги, лежало
  вне собственной проверки правила (сравнение по порядку не помогло: ряды
  Сухиничей-Главных те же, новое пересечение давали поздние шаги). Теперь
  правило работает только в последнем решении готового рисунка
  (`length_rule`, его ставит `build.cpp`), с тем же порядком вдоль рядов:
  всё до него — рисунок v0.77.0, а правило откатывает всё, что добавляет
  ошибку любого вида, так что ни у одной станции не больше лишних
  пересечений, плохих стрелок и наложений, чем с v0.77.0 (второй способ
  рядов остаётся, только если он не хуже первого, см. ниже). Шаг путей
  для поездов снова принимается по взвешенному счёту v0.77.0 (лишние
  пересечения 4, плохие стрелки 3, наложения 1).
- *Чего оно просит* (по пультам v0.77.0, до решения, при 0,75 первого
  захода): 19–24 Краснодара-1
  — 3–7 столбцов (было 1–2,5), 25–32 и 28, 29 — 6–7 (4,5), 51 и 58 — 7
  (5); 5, 7, 9 Тимашевской-1 — 9–10 (5); I, II, 3, 4 Брюховецкой — 8–12
  (3–6); 3 и 4 Витаминкомбината — 9 и 11 (5 и 7); 5 и 7 Титаровки — 8
  (5); 9 и 10 Староминской-Тимашевской — 9–10 (6), IV — 12 (9). В полном
  масштабе (оценка по пульту первого захода, квартиль 1,5 столбца на
  100 м): 19–24 Краснодара-1 — 5–11 столбцов, 1,4–1,55 на 100 м; 25–32 —
  9–10; 41–43 — 6; 1 и 2 — 20. Станции шире: они прокручиваются, пульты
  их сдвигают. До шести решений сверх прежних в последнем проходе делают
  сборку большой станции медленнее.
- *Междупутье* (те же движенцы, «Что происходит с междупутьем?»: в
  правой горловине Краснодара-1 от 2 до 1 — ряд, от 1 до 4 — три, от 4
  до 28 — четыре; после первого захода «с междупутьем не заметил
  изменений»). Линия путей (единица) держала один ряд через всю станцию,
  и группа коротких путей у одного конца держала свои ряды по всей
  ширине: 42 и 43 (от стрелки 12, у восточного конца) — между 1 и 4,
  25–27 (веер за стрелками 18 и 14) — между 4 и 28; в остальной станции
  эти ряды были пусты. Теперь ряды ищутся двумя способами (`rows.cpp`,
  `build.cpp`). Первый — как раньше. Во втором линия не соединяется
  через хвост тупика (тело, кончающееся упором) или кусок, уходящий в
  сторону (по прямой только первые 60 м: его дальний конец вне линии, с
  какой стороны ни смотреть), и у стрелок английской стрелки. Хвост или
  уходящий кусок — своя единица, её тянет на ряд её линии (вес 2 против
  1/(1 + d/6)² у соседа в d метрах поперёк), насколько позволяют её
  соседи; линия больше не берёт соседей хвоста и может сойти на соседний
  ряд у этой стрелки. Эти ряды начинаются и снизу, и сверху (группа под
  линией тогда висит на ней, а не подпирает её), остаётся тот, у которого
  энергия меньше, если он не выше. Второй способ раскладывается только
  там, где его энергия меньше, чем у первого, а рядов больше не более
  чем на один; остаётся он, только если в готовом рисунке лишних
  пересечений, плохих стрелок и наложений не больше, чем в первом. Где
  он пробуется, сборка станции идёт до двух раз дольше.
  *Второй заход.* Ряды не изменились (Краснодар-1: 2, 1, 4 и 28 на рядах
  28, 27, 24, 20). Снаружи не было видно, какое условие сработало, и два
  из них для этого случая были неверны. Мера была линейной (пустые ряды ×
  1/(1 + d/6)²): ровно разнесённые ряды и один широкий промежуток
  считаются одинаково, так что второй способ не мог выиграть там, где
  высоту станции задаёт её самая высокая стопка (здесь парк 25–32 и
  41–43: одиннадцать путей рядом с четырьмя линиями горловины). И линия
  могла сойти не больше чем на 4 ряда, а линии пути 5, чтобы дойти до
  28, нужно сойти мимо веера 25–27. Кроме того, спуск двигает по одной
  единице: линия, которую держит группа, стоящая под ней на полу,
  остаётся на месте. Теперь:
  - *Энергия*, как спуск взвешивает ряды (`row_energy`): по отношениям
    (пустые ряды между двумя)² × 1/(1 + d/6)². По ней выбирается
    начало и один из двух способов.
  - *Блоки* (`rows.cpp`, только во втором способе): единица и все
    единицы, плотно стоящие над ней (вверх) или под ней (вниз),
    сдвигаются на ряд вместе, где мера спуска падает. Мера — (ряды
    между − 1)² отношений, квадрат расстояния главных путей от середины
    и квадрат расстояния хвоста или уходящего куска от ряда его линии
    (саму линию к нему не тянет). Потом снова спуск, не больше 4 раз;
    каждый проход — не больше 8 кругов по всем единицам в обе стороны.
  - *Шаги*: хвост или уходящий кусок, чья линия сходит больше чем на 6
    рядов, снова соединяется с линией, и ряды ищутся заново (не больше
    двух раз), так что один дальний шаг больше не выбрасывает весь
    второй способ.
  - *Высота*: допускается на ряд больше, чем у первого способа.
  - *Что решило* — в отчёте (`Report::soft_rows`): несоединённые хвосты
    и уходящие куски, снова соединённые, наибольший шаг, ряды и энергия
    обоих способов, начало, сдвиги блоков, ошибки обоих рисунков и итог
    (нет хвостов и кусков, выше, ряды не ближе, больше ошибок,
    оставлен). Тест на контенте печатает его для Краснодара-1 и для
    каждого пульта Кубани вместе с рядами 2, 1, 4, 5Б и 28.
  *Третий заход.* Второй способ у Краснодара-1 вышел на 7 рядов ниже (40
  из 47) и с меньшей энергией, но с одним наложением, поэтому не
  остался; у большинства станций — «ряды не ближе». Два изменения:
  - *Одна мера для обоих способов*: у второго способа больше единиц, а
    значит, и отношений, и каждое добавляет свои пустые ряды; энергия
    первого способа по его меньшему числу отношений была ниже, даже где
    его ряды дальше друг от друга. Теперь оба меряются по отношениям
    второго способа, ряды первого берутся единица за единицей через их
    прогоны (`rows_from` у `row_energy`).
  - *Где наложение*: отчёт перечисляет каждое наложение (не больше 8)
    по концам двух линий и точке, где они касаются
    (`Report::overlap_places`, у второго способа — в
    `Report::soft_rows`); тест на контенте и `openrts-signalling` их
    печатают. Наложение надо исправить там, откуда оно берётся; проверка
    остаётся как есть.
- *Платформы* («платформа по всей длине пути, а на схеме отображается
  маленькая»; после первого захода «платформы короткие»; после второго
  «сделаны криво»). Их
  протяжённость верная: метры платформы переносятся на нарисованную
  линию пути так же, как секции (1А Краснодара-1: 77–356 м из 74–361 м,
  97 % пути). Короткими они выглядели по двум причинам: сам путь
  нарисован коротко (путь 5 Тимашевской-1 и его п.5 — теперь он просит
  вдвое больше столбцов), и голова и имя светофора внутри полосы
  платформы у концов пути, где полоса уступала (тестеры 2026-12-21): у 2А
  Краснодара-1 оставалось 40 % линии, у 3А и 4А — 44 %, у 1Б — 42 %, у 5А
  — 63 %. Теперь полоса режется только там, где её пересекает линия
  (`build.cpp`, `clear_platforms`: надписи по-прежнему выбирают её
  сторону и полосу — остров между двумя путями или полосу сбоку пути, —
  но больше её не режут), а пульт рисует сначала полосы, потом подложку
  под каждой надписью и светофором поверх полосы (фон, смешанный на 25 %
  с цветом платформы, только там, где она задевает полосу), потом
  надписи и светофоры (`draw.cpp`): надпись читается, полоса сохраняет
  всю длину и слабо видна за ней. Отодвигать надписи не стали: голова
  выходного стоит у каждого конца пути, у одного из них — со стороны
  платформы, что ни делай, а сдвиг надписей менял бы каждую раскладку.
  Для тонкой полосы рядом с надписью нет места: имена занимают 0,18–0,48
  полосы ряда, боковая полоса — 0,12–0,36.
  *Второй заход.* Полосы шли во всю длину, но лежали криво: у
  Краснодара-1 1А и 1Б — в сторону 2, 4А — в сторону 3, один остров
  накрывал 5 и 6, а они в 5 м друг от друга. Толщин было три при трёх
  отступах. Острова сужались между надписями и потому лежали под НМ2АП и
  НМ5АП. Сторона бралась по тому, где идут линии, полоса — по надписям.
  Теперь:
  - *Сторона по местности* (`rows.cpp`, `platform_sides`). Элементы TDB
    её не говорят: у Кубани у всех одни и те же флаги. Через каждые
    20 м платформы ищется ближайший путь слева и справа: линии в
    пределах 35° от её пути, их ближайшая точка в пределах 15 м вдоль и
    2,5–40 м поперёк. Платформа стоит с той стороны, где медиана места
    7 м и больше, а с другой меньше (остров шириной 4 м с габаритами,
    край боковой платформы), или, если место есть с обеих, с той, где
    его больше на полметра. Слева по росту s — это сверху на схеме, как
    в отношениях рядов. У Краснодара-1: 1 — с внешней стороны, 2 и 3 —
    остров (12,4 м между путями), 4 и 5 — тоже (14–15 м), 6 — в сторону
    7 (14,6 м); 1 и 2, 3 и 4, 5 и 6 — в 5 м.
  - *Режут только линии* (`clear_platforms`). Надписи больше не
    сдвигают, не сужают и не режут полосу. Надпись поверх полосы, теперь
    исключение, сохраняет свою подложку.
  *Третий заход* (на пульте стало хуже: у Краснодара-1 полосы одного
  острова — 2А и 3Б; 4А, 4Б-5Б и 5А — стояли на разной высоте,
  накладывались и висели в пустых рядах; оставленные ряды открыли широкую
  пустую полосу между 4 и 5; 6А и 6Б висели под 6). Пожелание: один
  остров — одна линия полос посередине между его двумя путями, полосы
  секций на одной высоте встык; боковая платформа на одном постоянном
  отступе от пути; пустых рядов под полосу нет: в промежутке в один ряд
  полоса рисуется в нём, а надписи этих путей уходят на их внешние
  стороны. Теперь:
  - *Ряд не оставляется* под полосу (разрыв 2 у отношения убран): ряды
    снова как у v0.77.0.
  - *Полосы ставятся после рядов* (`rows.cpp`, `place_platforms`), вдоль
    линии пути платформы (ряд её единицы). Неизвестная сторона: две
    такие платформы на линиях в ряд друг от друга, перекрывающиеся вдоль
    станции, смотрят друг на друга; любая другая — в сторону, где нет
    линии в ряд от неё вдоль неё, иначе наружу. Следующая линия в ту
    сторону — ближайшая единица, перекрывающая отрезок платформы на 10 м
    или треть его. Остров — платформы, смотрящие друг на друга с двух
    линий без линии между ними, вместе с каждой платформой на этих двух
    линиях, смотрящей на другую, в пределах 30 м от них вдоль станции;
    все его полосы — одна полоса, заполняющая промежуток между двумя
    рядами, не больше двух рядов (до *Полос у своих линий*, ниже, — одна
    линия толщиной 0,4 ряда посередине). Любая другая платформа —
    боковая, её полоса толщиной 0,4 ряда, ближний край в
    `platform_margin` (0,22 ряда) от своей линии (было 0,3).
  - *Одна полоса там, где они сходятся* (`build.cpp`, `emit_platforms`).
    Каждая платформа переносится вдоль линии своего пути, как раньше;
    полосы с одними нижним и верхним краем (острова, одной стороны пути),
    которые накладываются, касаются (0,35 столбца) или чьи платформы лежат в
    пределах 30 м друг от друга вдоль станции, рисуются одной полосой,
    встык.
  - *Надписи — на сторону без полосы* (`labels.cpp`, `label_items`).
    Голова и имя светофора или номер пути, у которых с их стороны линии
    есть полоса с серединой меньше чем в ряду от линии (боковая, островная
    в промежутке в один ряд; в промежутке в два ряда полоса острова
    заполняет его, и надписи остаются на своей стороне, на её подложке)
    и в пределах 60 м от её платформы вдоль станции, уходят на другую сторону линии, если
    там полосы нет (`SignalGlyph::other_side`, `Label::below`; пульт и
    подсчёт надписей рисуют их так, файл раскладки хранит их как
    `other_side` и `below`). Так делается последнее решение готового
    рисунка, вместе с правилом длины; оно остаётся, если у рисунка не
    больше лишних пересечений, плохих стрелок, наложений и отброшенных
    ограничений, чем раньше; иначе надписи остаются где были и
    применяются только длины путей (надпись поверх полосы тогда с
    подложкой).
  - *Место на другой стороне* (`labels.cpp`, `label_items`; ДСП
    2026-12-24: пути 5 и 6 Краснодара-1 лежат в одном ряду друг от друга,
    полоса 5 над ним, полоса 6 под ним, и оба увели свои надписи в
    междупутье между ними, имена друг на друге). Надпись уходит на другую
    сторону, только если в промежутке там есть место: если следующая
    линия с той стороны в одном ряду рядом с надписью (единица того ряда
    в пределах 60 м от неё) и в том же месте увела бы туда свои надписи,
    не уходит ни одна, и каждая линия оставляет надписи со стороны своей
    полосы, на подложке.
  - *Ни одного нового наложения ни в одном виде* (`build.cpp`,
    `keep_label_sides`). Виды готовой раскладки (вся станция в своём
    окне, каждый её парк) считаются дважды: как нарисовано и на тех же
    столбцах со всеми надписями на своих сторонах. Если в виде как
    нарисовано больше пар надписей друг на друге, перенесённая надпись
    из пары, которой во втором рисунке нет, возвращается на сторону
    своей полосы (одна надпись из каждой такой пары), и виды считаются
    снова, пока ни в одном нет больше. Подсчёт надписей называет для
    этого надписи каждой пары (`overlapping_labels`: светофор — по имени
    и месту, номер пути — по секции, тексту и ряду).
  - *Имя светофора в столкновении в виде парка* (`build.cpp`,
    `park_view`). После того как номера путей сдвинуты вдоль своих
    линий, имя светофора, всё ещё в столкновении, уходит на другую
    сторону своей линии, если в виде парка тогда меньше наложений и не
    больше надписей на огнях. Ряды теперь ближе между соседями, и
    надписи горловины, которым столбцы не дают места (оно есть только у
    путей парка и горловин рядом с ними), могут встретиться в виде
    парка: проваленная проверка Парка прибытия Краснодара-1 — это М74
    над своей линией и М56 под линией рядом выше, а не надпись,
    перенесённая с полосы.
  - *Промежуток платформы — не больше двух рядов* (`rows.cpp`,
    `close_platform_gaps`; движенцы 2026-12-24 по картинкам пульта:
    «сделано лучше, но между 2 и 3 путём междупутье всё ещё большое»:
    остров Краснодара-1 между 2 и 3 был высотой в три ряда, его полоса —
    посередине пустой полосы). Ряды строятся до надписей и их не видят:
    промежуток был от рядов. К востоку от станции между линией 2 и рядом
    линии 5 лежат четыре линии (1, 43, 42, 41), на станции — только 3 и
    4: там два ряда лишних. 3 и 4, главные пути, которые тянутся к
    середине, держались внизу, на путях станции, так что лишние ряды ушли
    в промежуток острова — его линии в 12,4 м друг от друга и мало весят
    в мере рядов. Теперь после рядов линия платформы и следующая линия с
    её стороны (как их находит `place_platforms`), отстоящие больше чем
    на два ряда, сводятся по ряду за раз: блок единиц сдвигается к другой
    линии промежутка (линия платформы — к линиям, на которые она смотрит,
    или они — к ней), с каждой единицей, которую он толкает в сторону
    сдвига (без запаса ряда), и с каждой, которую он оставил бы позади
    плохо: соседом в ряду от него с другой стороны, идущим рядом вдоль
    платформы или в пределах 30 м от неё, соседом в двух рядах с
    платформой между ними или тем, от которого этот проход уже отодвинул
    его на ряд. Сосед в ряду от него в другом месте может получить один
    пустой ряд. Из блоков, которые сохраняют нижний и верхний ряд и
    уменьшают сумму рядов платформ сверх двух, сдвигается тот, что
    оставляет позади меньше всего длины таких рядов, затем меньший; и
    снова, пока такой есть. Оставленный способ рядов раскладывается
    заново на так сдвинутых рядах, и этот рисунок остаётся, если в нём не
    больше лишних пересечений, плохих стрелок и наложений, на пульте не
    больше надписей друг на друге в окне и последний проход не меньше
    (`Report::platform_gaps`). На Краснодаре-1 3 и 4 поднимаются на ряд
    вместе: 2, 3, 4, 5 — в рядах 25, 23, 22, 20, полоса каждого острова —
    в пустом ряду между его путями, а линия 4 к востоку от платформ —
    рядом выше линии 5 там. Надписи острова, которые не помещаются в его
    промежуток, остаются на его полосе с подложкой.
  - *Полосы у своих линий* (ДСП 2026-12-24 по картинкам того захода:
    «на схеме 3, 4 путь без платформ, проверь платформы везде!».
    Платформы настоящие: в TDB п.3АП, п.3БП, п.4АП и п.4БП, в 3D —
    перроны, острова 2/3 и 4/5; полоса толщиной 0,4 ряда одна посередине
    промежутка в два ряда читалась как ничья). Теперь край полосы у
    линии её пути — в `diagram::platform_margin`, 0,22 ряда, от неё (на
    пульте при 44 px на ряд — 10 px от середины линии), так что полоса
    везде читается как платформа этого пути: полоса острова заполняет
    промежуток до этого отступа от каждой линии (толщиной 0,56 ряда в
    промежутке в один ряд, 1,56 — в два); полоса боковой платформы
    толщиной `platform_bar`, 0,4 ряда, ближний край — в том же отступе
    от своей линии; остров в промежутке больше двух рядов (который
    `close_platform_gaps` не смог свести) — по боковой полосе у каждой
    линии, а не блок во много рядов высотой. Где между двумя линиями
    острова над одной из его платформ идёт горизонтальная линия
    (`emit_platforms`; столбцы рисуют линию длиннее её отрезка на
    местности: в Марцево путь 3 над началом платформы 4), каждая
    платформа острова — боковая полоса у своей линии. Стороны надписей
    решаются как раньше: полосы рядом с надписью — те же; только остров
    в промежутке больше двух рядов, теперь две боковые полосы, уводит
    надписи своих путей на другие стороны, где есть место. Ряды, длины и
    защиты не меняются. На Краснодаре-1 (ряды 1, 2, 3, 4, 5 — 26, 25,
    23, 22, 20) полоса 2/3 — от 23,22 до 24,78, полоса 4/5 — от 20,22 до
    21,78, боковые полосы 1 — от 26,22 до 26,62, полоса 6 под ним — от
    18,38 до 18,78.
  - *Проверка каждой платформы* (`diagram::check_platforms`;
    `openrts-signalling --root <игра> --route <имя> --platforms`, с
    `--route "*"` — каждый маршрут в `ROUTES`). Для каждой платформы на
    пульте каждой станции: её длина на горизонталях её пути (её метры в
    столбцах на метр самого куска) и из неё столбцы, которые покрывает
    полоса со стороны, куда её ставит местность
    (`LayoutSource::platform_sides`; где местность не говорит — со
    стороны, где она нарисована): полоса целиком с той стороны, без
    горизонтальной линии между ними, ближний край в пределах отступа (и
    0,03). Нарисована, если это покрывает 3/4 её длины; иначе — нет её,
    не с той стороны, далеко от линии или коротка. Утилита ещё
    перечисляла платформы станций в TDB (элементы платформ с именем
    станции, кроме остановочных пунктов «о.п.»), которые не стали
    платформой ни одного её пути (теперь она разбирает каждый элемент
    платформы по тому, где он лежит: *Платформа там, где она лежит*,
    ниже). На рисунках девятого захода девяти
    маршрутов со станциями (485 платформ станций, посчитано скриптом по
    их файлам раскладки), если взять отступом прежний ближний край 0,3,
    так не были нарисованы 44: 38 островов в промежутках в два ряда и
    больше, их полосы в 0,8–2,3 ряда от линий; I и II Междуреченска —
    остров высотой в одиннадцать рядов, полоса в 5,3 ряда от линий; 21
    Одиничной и 1Б Iловайська — в части промежутка в три и в четыре ряда
    линия между ними; 4 Марцево — над её началом линия 3; Березовский —
    от данных (ниже). Из-за данных маршрута нарисовать нельзя: «7 п.
    (нет плтформ).» Березовского не называет пути; платформы Lviv и
    Malohitovka («1», «2») не называют путей, а у их станций нет путей в
    области; платформы остановочного пункта («о.п. Площадка» у
    Атамановского) не принадлежат станции.
  - *Платформа там, где она лежит* (диспетчеры 2026-12-24, «проверь
    платформы везде»; `slice.cpp`). Проверка всех маршрутов показала у
    Kievskij_hod три платформы на пультах из примерно 290: его пути
    называет база маршрута (4 надписи путей, 459 путей базы), его
    платформы — «Внуково 3 путь», «Москва-Пасс-Киевская 19 путь», «Ямполь
    I», а срез брал только платформу, чей собственный текст «<станция>
    п.<путь>» дал один из путей станции. Теперь платформы станции — это
    ещё и любой другой элемент платформы в её области хотя бы на половину
    его длины, как бы ни назывались он и его путь (по надписи, по базе,
    никак); его путь — путь станции, с которым он больше всего совпадает
    на их кусках (`Slice::Platform::track`, -1 — ни один;
    `Slice::Platform::mark` — его отметка). Сторона, полоса и проверка —
    как у любой платформы. Кроме платформ остановочного пункта
    (`diagram::stop_platform`: «о.п.», украинские «з.п.», «зп.»), даже в
    области станции («о.п. МЖК» Краснодара-1 на его пульт не идёт), и
    кроме отметок короче 8 м (`diagram::shortest_platform`: «Притомская»
    2 м, «Путевой пост 912 км [нет платформы]» называют место), если
    только они не дали путь, как раньше. Текст, который говорит лишь
    станцию и путь, не пишется и в таких написаниях: имя станции
    (возможно сокращённое, с пробелом вместо дефиса или с пометкой в
    скобках) или ничего, затем номер пути, «путь» до или после него,
    римская цифра вместо арабской («Брянск-Орловский 1 путь», «Нара
    (Наро-Фоминск) 9 путь», «Имшана путь 3б» у 3б, «Живодовка I» у 1);
    не пишется и одно лишь имя станции («Аэропорт» на Аэропорту); имя
    другого места остаётся («Терминал 1» на Аэропорту). `--platforms`
    утилиты разбирает каждый элемент платформы маршрута: на пультах (и на
    двух и больше), остановочного пункта в области станции или на
    перегоне, имя места, у места без пульта (остановка на перегоне или
    станция, ни одного пути которой маршрут не называет: «ст.Мшана» Lviv),
    станции, но вне её области, в области, но ни на одном пульте; и
    называет платформу, нарисованную не у той станции, что в её имени.
    Скриптом по срезам десятого захода 11 маршрутов: платформ на пультах
    489 → около 690 (Kievskij_hod 3 → 184 на 51 станции, Chernyshevsk 90 →
    99, Novokuznetsk 70 → 76, Stepy 106 → 107–109, TestRoute 4 → 6; Kuban,
    DZHD, Pavlovsk и Uspensk без изменений). Из 312 элементов платформ
    Kievskij_hod 18 — остановочных пунктов на перегонах и 109 — у мест
    без пульта (остановки: «Матвеевская 1», «Переделкино 2»); один,
    «Брянск-Восточный», лежит в 44–120 м за входным ЧБО станции, вне её
    области, — из-за данных маршрута. Два места одной станции («Каспийск -
    Курорт» и «Каспийск-Курорт» Chernyshevsk, «Водный» и «рзд. Водный»
    Novokuznetsk) рисуют платформы в обеих своих областях: 14 элементов
    платформ на двух пультах — от вывода станций, а не от этого правила.
  - *Узкие острова* (тестеры 2026-12-24: «слишком широкие платформы
    получились посередине, сделай их более узкими, это же схематичное
    изображение»; `rows.cpp`, `build.cpp`). Полоса острова одной толщины
    при любом промежутке, `diagram::island_bar` = 1 − 2 ×
    `platform_margin` = 0,56 ряда, посередине промежутка: в промежутке в
    один ряд её края в `platform_margin` от каждой линии, в промежутке в
    два — в 0,72 от каждой (раньше она заполняла промежуток, 1,56). Чтобы
    свести две линии острова на расстояние в ряд, `close_platform_gaps`
    получает `island_most`: с 1 промежуток острова (платформа напротив
    платформы на линии, к которой она обращена, обращённой назад через тот
    же промежуток, в пределах 30 м вдоль станции) может быть в один ряд,
    у любой другой платформы — в два; сосед через такой промежуток — тот,
    кого сдвиг не может оставить ещё на ряд дальше. `build()` делает оба
    сдвига на рядах каждого способа; сдвиг до двух рядов раскладывается и
    остаётся, как раньше, затем сдвиг до одного ряда, который остаётся, если
    он оставляет меньше островов шире ряда (`wide_islands`), а у его рисунка
    не больше недостатков, не больше надписей друг на друге
    и последний проход не меньше, чем у рисунка, оставленного до того (а
    значит, не хуже и способа без сдвига); `Report::island_gaps` говорит,
    что решило (утилита печатает это под промежутками платформ). Где
    промежуток остаётся в два ряда, полоса стоит посередине;
    `check_platforms` считает полосу посередине между линией и следующей
    горизонтальной линией с той стороны, не дальше двух рядов (в пределах
    0,03), стоящей у своей линии. Боковые полосы остаются толщиной 0,4 и в
    0,22 от своей линии. Надписи: середина полосы посередине — в ряду от
    каждой линии, поэтому надписи двух линий остаются на своих сторонах,
    теперь с местом между линией и полосой. Собственное имя платформы
    пишется внутри её полосы, только если помещается, поэтому на узком
    острове оно пишется редко.
  - *Пересечения плана — один раз за сборку* (`crossings.cpp`,
    `build.cpp`). Лишняя раскладка сдвига до одного ряда сделала обзор
    Краснодара-1 1,9 с — больше 1,5 с теста. Профиль теста по выборкам
    показал, что около девяти десятых времени Краснодара-1 и четыре пятых
    времени других станций уходит на то, что `count_crossings` ищет
    пересечения на местности: линии рёбер на земле, по многу точек в
    каждой, отрезок против отрезка — заново при каждом подсчёте рисунка
    (каждый вариант рядов, столбцов, правила длины). Эти линии и концы
    рёбер остаются такими, какими их сделал `prepare()`, поэтому `build()`
    теперь находит пары один раз (`real_crossing_edges`, хранятся в
    `Work::real_edge_pairs`, общие для копий), а каждый подсчёт их читает;
    нарисованные линии берутся один раз за подсчёт, а не три. Рисунки те
    же, только быстрее.
- *Надписи друг на друге на пульте — как недостаток* (пульты всех
  маршрутов против v0.77.0, `openrts-signalling --all --console`,
  наложения надписей в окне: 15 → 17; хуже Краснодар-1 0 → 1,
  Междуреченск 1 → 3, Павловск-I 0 → 1). В раскладке пульта число
  надписей друг на друге в его окне (`Report::whole`, как `build()`
  заканчивает рисунок: выпуск, потом `keep_label_sides`) считается до
  последнего решения и для каждого его варианта. Надписи с полос вместе
  с масштабом станции остаются, только если это число не растёт; иначе
  один масштаб станции, если число не растёт; иначе рисунок как был
  (`Report::last_pass`, `labels_before_last`, `labels_last`). *Второй
  заход* (первый ради одной пары снимал всё правило длины: пульт
  Краснодара-1 потерял масштаб, 19–24 снова 0,34–1,03 столбца на 100 м
  рядом с 1,40–1,54 у 9–16). Теперь это число — часть поиска самого
  правила длины, как его недостатки (`Work::label_pairs`, задаётся для
  последнего решения пульта: рисунок, выпущенный на столбцах, как они
  стоят): пробуются все его ограничения, а где число растёт — половины
  по отдельности, и каждая остаётся, если не добавляет пары; на пульте
  до 24 попыток (в остальных случаях 6), так что короткими остаются
  только пути у столкновения. Где надписи с полос со своим решением
  добавляют пару, сначала кладутся одни длины, а потом надписи
  переносятся с полос на тех же столбцах (`keep_label_sides` возвращает
  только те, что в новых парах); это остаётся, если число не растёт.
  *Третий заход* (все пути пульта Краснодара-1 — 1,6–2,0 столбца на
  100 м, кроме 19–24, оставшихся на 0,34–1,03: поиск нашёл, что именно
  они приводят номер стрелки 152 на имя Г1). Теперь пара смягчается до
  подсчёта (`build.cpp`, `ease_label_pairs`): номер стрелки из пары
  уходит на другую сторону своей стрелки (`SwitchGlyph::other_side`, его
  место отражено через остряк, штрих остаётся; файл раскладки хранит это
  как `other_side`; пульт и подсчёт надписей рисуют так), иначе имя
  светофора из неё — на другую сторону своей линии; каждое остаётся,
  если в окне тогда меньше пар и не больше надписей на огнях и на
  линиях. Так делают подсчёт правила длины, последнего прохода и готовая
  раскладка пульта, поэтому попытка правила, которая приносит такую
  пару, видит её смягчённой и оставляет свои пути длинными.
  Второй
  способ рядов остаётся, только если в его готовом рисунке их не больше,
  чем в первом (`SoftRows::labels`, `labels_whole`; итог «больше надписей
  друг на друге»). Обзор так не считается: его надписи прячутся по
  масштабу, а у его парков свои виды. Ни одна из пар не была
  перенесённой надписью: 152 / Г1 Краснодара-1 — на рядах второго
  способа (плюсовой путь стрелки там нарисован по диагонали вверх),
  190 / 174, 174 / М125, 170 / 164 Междуреченска и Ч9Б / 9Б Павловска-I —
  на рядах первого способа, от последнего решения. Где у пульта во
  втором способе их больше, пульт остаётся на рядах первого.
- *Проверки.* `openrts.diagram_builder`: горочная чаша, её шесть путей
  по 880–1100 м, каждый не короче floor(0,75 × метры / 90) − 1 столбцов
  по горизонтали в обзоре и в раскладке пульта, без лишних пересечений,
  наложений и плохих стрелок; `openrts.content.diagram_builder`: 19–24
  Краснодара-1 каждый не меньше 0,7 медианы 9–16 в столбцах на метр (было
  0,17–0,61 от 1,27, в первом заходе порог 0,4), ряды 2, 1, 3, 4, 5Б и 28
  печатаются вместе с тем, что решило второй способ рядов, и его
  наложениями, надписи друг на друге обоих способов и последний проход,
  промежутки платформ больше двух рядов и что с ними стало, печатаются надписи, перенесённые с полос, и по именам наложения
  надписей в каждом парке; на пультах
  Кубани каждая платформа нарисована по горизонталям своего пути со
  своей стороны у своей линии не короче 0,75 своей длины
  (`check_platforms`), под полосой нет линии, каждая полоса — боковая
  толщиной 0,4 ряда или островная толщиной `island_bar`, и ни одна не
  ближе `platform_margin` к линии; платформы
  Краснодара-1 — со своих сторон по местности (у 1, 3, 5 над линией, у
  2, 4, 6 под ней), полосы островов между 2 и 3 и между 4 и 5 — каждый на
  одной линии посередине между двумя путями, толщиной `island_bar`, а эти
  пути — не дальше двух рядов друг от друга; п.5
  Тимашевской-1 покрыт полосами рядом с путём 5 на своём месте и своей
  длины в столбцах на метр самого пути 5. Границы подняты под более
  широкий рисунок: обзор Краснодара-1 — не шире 180 столбцов (было 150) и
  не дольше 1,5 с (1 с), пульт Староминской-Тимашевской — не шире 140
  столбцов (120); обзор Краснодара-1 — снова не выше 46 рядов (50, пока
  под платформы оставлялся ряд).

### Этап 2: один интерфейс чтения

**Строит.** `SignallingView` с его четырьмя каналами; `rts_view` поверх
`SignalSystem`; каждый читатель переведён на него.

**Файлы.** Новые: `include/openrts/signalling/view.hpp`,
`signalling/src/rts_view.cpp`. Изменённые: `simulation/src/klub.cpp`,
`trainplugin/src/dll_world.cpp`, `simulation/src/electronic_map.cpp`,
`simulation/src/traffic.cpp`, `viewer/src/signal_view.cpp`,
`trackmap/src/track_map.cpp`, отправитель 0x460C в `game_server.cpp`.

**Готово, когда:** проверки рендера светофоров на Кубани не изменились
(ноль отличающихся пикселей, TAA/DLSS выключены); `klub_test`,
`electronic_map_test`, тесты трафика, `server_test` без изменений; ни один
читатель не включает `signals.hpp`, кроме `rts_view` и хоста RTS.

### Этап 2а: коды АЛС по участкам поверх базы RTS

Движенец среди тестеров (2026-12-13): модель цепи (питающий и релейный
концы, шунт, отказы) не нужна, нужно кодирование АЛС по изолированным
участкам, слоем поверх нынешней базы RTS, концы участков для начала —
светофоры (их маркеры в TDB).

**Строит.** В режиме RTS `cab()` у `rts_view` даёт код участка, на котором
стоит голова поезда, а не код из показания следующего светофора, видного
впереди: участки идут от светофора до светофора (каждый светофор —
изолирующий стык, конец рельсовой цепи), каждый кодируется светофором на
дальнем конце (красный — КЖ, жёлтый — Ж, зелёный — З; строки — данными,
в них прежние заметки движенца о кодах); станционные пути кодируются
только по установленному поездному маршруту, боковые и маневровые — нет.
Код меняется там, где голова проходит стык, а не за сколько-то метров до
светофора.

Что о некодированных участках уже говорит контент (тестеры, 2026-12-13):
большинство маршрутов по отклонению не кодируются; маршруты отмечают их
головами `T_Always_W` (скрипт всегда даёт RESTRICTING) на съездах и
стрелках в обе стороны, чтобы в RTS поезд прямо получал зелёный, на бок —
два жёлтых, а за светофором — белый на локомотивном; целые пути не
кодируются на Успенске и Чернышевске. Этап 2а сохраняет работу этих
маркеров: участок, кончающийся головой `T_Always_W`, кода не несёт
(белый). Жёлтый на локомотивном может означать и жёлтый, и мигающий
жёлтый, а при четырёхзначной АБ — зелёный с жёлтым; команды КЛУБ-У К280 и
К282 (машинист сообщает, что следующий после жёлтого или белого не
красный) есть потому, что коды не передаются через светофор: это сторона
КЛУБ, логика поезда (дело пользователя), а не кодирования.

**Файлы.** Новые: `signalling/src/cab_coding.cpp`, `tests/cab_coding_test.cpp`.
Изменённые: `signalling/src/rts_view.cpp`; `simulation/src/klub.cpp` читает
его через `cab()` (этап 2). DLL локомотивов по-прежнему видят показания
впереди (свою АЛСН они делают сами).

**Готово, когда:** прогон по сценарию на Кубани и Успенске меняет код КЛУБ
на стыках и только там; участок перед красным даёт КЖ от своего стыка;
боковой путь — никакого; задержки кодов КЛУБ (`klub_test`) в силе; рендер
светофоров RTS и `server_test` без изменений.

### Этап 3: родная модель, без окна

**Строит.** Вывод (шаги 1–10), `signalling.json5` и выведенный файл с
ключами и `was`, правила (`cis_rules`, шаблоны как встроенные данные),
движок (обратный индекс, раунды, таймеры), выводимое показание RTS,
`native_view`. Только предпросмотр: вьюер рисует родные линзы на одной
станции маршрута RTS наложением, в игре ничего.

**Файлы.** Новые: `include/openrts/signalling/{derive,rules,engine,view,
signalling_file,keys}.hpp`, `signalling/src/derive_*.cpp`,
`signalling/src/cis_rules.cpp`, `signalling/data/cis/*.json5`,
`cmake/embed_data.cmake`, `tests/signalling_derive_test.cpp`,
`tests/cis_rules_test.cpp`, `tests/signal_engine_test.cpp`.

**Готово, когда:**
- Кубань: 56 входных, 76 проходных, 341 маневровый; функции совпадают у
  ≥ 698 из 746; Успенск ≥ 836 из 878; каждый станционный маршрут `.rtsdb`
  найден среди сгенерированных (или указан с причиной);
- выведенный файл побайтно одинаков между запусками и машинами; правки
  `signalling.json5` переживают пересборку; изменённый источник под правкой
  даёт конфликт, а не перезапись;
- правила СНГ: последовательности АБ-3 и АБ-4 за поездом; маршрут на
  боковой путь — два жёлтых, верхний мигает, когда следующий открыт;
  пригласительный; маневровые лунно-белый и синий; у выходного два зелёных
  или указатель — смотря по светофору; коды АЛС по секциям; показание RTS
  совпадает со смыслом;
- движок: пересчёт грязных = полный пересчёт на случайных изменениях;
  1 поток и 8 потоков дают побайтно одинаковые состояния; колеблющаяся
  пара показывает `stop` с `unsettled`, попадает в отчёт раз в минуту и
  успокаивается, когда меняется её вход; таблица, не дошедшая ни до одной
  строки, показывает `stop` с `rule_failed`; ни один светофор никогда не
  разрешает после неудачного или незаконченного вычисления;
- `Indication` несёт маршрутные указатели СНГ в `displays` и АЛСН в `cab`;
  `data` и `extra` остаются пустыми;
- предпросмотр рисует родные линзы на Титаровке (первая станция по
  умолчанию) с ползунком свободных блок-участков.

### Этап 4: схема на пультах

**Строит.** Отрисовку `diagram_ui` (стили АРМ и релейного пульта), окна
пульта ДСП (экраны 01–19, 34–37 без правки), `dispatch_client`, сообщения
протокола v2 32–40, районы управления как модель (станция = район по
умолчанию), парки, журнал, выбранный поезд. И в режиме RTS (станции и
секции этапов 1 и 1а).

**Файлы.** Новые: `include/openrts/diagram/draw.hpp`, `diagram/src/draw_*.cpp`,
`include/openrts/net/v2/signalling.hpp`, `net/src/v2/signalling.cpp`,
`dispatch/src/*`, `server/src/signalling_host.cpp`. Изменённые:
`viewer/src/track_control.*` (его меню маршрутов вызывают те же команды),
`viewer/src/console_panel.*`, `viewer/src/net_session.*`,
`server/src/game_server.cpp`, `server/src/server_window.cpp` (вкладка
схемы), `ui/src/text*.cpp`.

**Готово, когда:**
- каждый экран 01–19 и 34–37 есть таким, как нарисован (или его отличие
  записано в этом документе);
- маршрут, заданный щелчками по схеме, его предпросмотр и причины отказа
  совпадают с серверными (тест по сценарию через сообщения v2);
- боты без окна (`openrts-bots`) на двух пультах одновременно задают и
  отменяют маршруты на одной станции: реплицированное состояние после
  каждого тика равно серверному; список изменений уходит в пределах
  одного тика;
- Краснодар-1 на Кубани открыт по паркам, вживую; вся станция и каждый
  парк читаются при 100 % и 150 % (подписи как на этапе 1а, поиск находит
  каждый светофор, путь и поезд), как на экране 46;
- игровой и профессиональный вид на одной станции: подсказки только в
  первом, командная строка с клавиатуры во втором; набор правил сервера
  для обоих один;
- старые меню карты по-прежнему работают (они шлют те же команды);
- репликация: тест теряет, переставляет и портит `sig_changes` между
  сервером и пультом-ботом; клиент замечает каждый разрыв по `prev`,
  показывает «нет данных», заново синхронизируется и в итоге совпадает с
  сервером; несовпадение дайджеста (изменение, нарочно применённое дважды)
  ведёт к повторной синхронизации; перезапуск сервера (новая эпоха)
  заставляет клиента взять полный снимок.

### Этап 4а: АРМ отдельной программой

Родной сигнализации не требует: начинается с сегодняшнего пульта в режиме
RTS и может идти до этапа 1, сразу после шага 1 протокола v2 (построен).
Родные окна этапа 4 входят в него по мере готовности.

**Строит.** Библиотеку `dispatch/` с перенесённым в неё без изменений
сегодняшним пультом (Track control, панель пульта, игроки, чат, голос,
вызов по радио, звонок, сетевая сессия пульта; вкладка распорядителя
отдельно от железнодорожной работы); `openrts-arm`, который
принимает её в своём окне, с формой запуска, и рисует через OpenGL (цель
ImGui разделена, WebGPU в нём нет); окна как экземпляры, которые
вытаскиваются в окна ОС (multi-viewport, сторона OpenGL в ImGui), раскладки
для роли и сервера; игровой клиент, который принимает ту же библиотеку;
линии пути с сервера для АРМ без маршрута; кнопку лаунчера.

**Файлы.** Новые: `dispatch/CMakeLists.txt`, `include/openrts/dispatch/*.hpp`,
`dispatch/src/*` (перенесены из `viewer/src/track_control.*`,
`console_panel.*`, `players_panel.*`, `chat_window.*`, `console_bell.*`,
`radio_call.*`, пультовой части `net_session.*`), `arm/CMakeLists.txt`,
`arm/src/main.cpp`, `arm/src/arm_window.cpp` (окно, форма запуска,
докинг, раскладки), `include/openrts/dispatch/transport.hpp` (сейчас TCP,
WebSocket для 4б), `include/openrts/net/v2/track_lines.hpp`,
`net/src/v2/track_lines.cpp`. Изменённые: `viewer/CMakeLists.txt`,
`viewer/src/viewer_scene.cpp`, `viewer/src/window_viewer.cpp` (принимают
библиотеку), `server/src/game_server.cpp` (линии при входе пульта),
`CMakeLists.txt` (цели ImGui разделены: ядро, `_wgpu`, `_gl`),
`game/src/launcher.cpp`, `ui/src/text*.cpp`, `docs/server.md`.

**Готово, когда:**
- `openrts-arm` входит на сервер Кубани как ДСП и делает всё, что сегодня
  делает пульт в игровом клиенте (маршруты, стрелки, светофоры, плашки,
  звонок, чат, голос, вызов по радио), без установленного маршрута;
- он готов к работе в пределах 5 с после входа и берёт малую долю памяти
  игры (измерено на Кубани и записано здесь);
- WebGPU в нём нет: `openrts-arm.exe` не линкует `openrts_renderer` и не
  зависит от `wgpu_native.dll` (связи проверяет тест `openrts.deps`, файл —
  `dumpbin /dependents`); он работает на OpenGL 3.0 и на программном
  `opengl32.dll` из Mesa с приемлемой скоростью (измерено);
- режим пульта в игровом клиенте работает как раньше, те же окна;
- вытащенное окно пульта становится окном ОС со своим заголовком и кнопкой
  на панели задач, работает на втором мониторе (клики, меню, диалоги
  открываются там), пристыковывается обратно; два окна Track control двух
  станций одновременно; раскладка возвращается после перезапуска, а при
  отключённом мониторе его окна возвращаются в главное;
- простаивающий АРМ с тремя окнами ОС рисует только при изменениях
  (измерено: процессор и видеокарта почти без нагрузки);
- вкладка распорядителя в АРМ без маршрута: состав поставлен на карту,
  сдвинут, назначен владелец, запущен поезд трафика, время и пауза; при
  отделённом праве в АРМ ДСП вкладки нет, а сервер отказывает в таких
  командах с причиной;
- масштаб интерфейса и размер шрифта: каждое окно пульта при 100 %, 150 %
  и 200 % без текста за краем; окно, перенесённое на монитор с другим
  масштабом Windows, берёт его; панели подробностей сворачиваются, а
  раскладка «Компактный» оставляет одну схему;
- боты: АРМ и пульт игрового клиента на одной станции одновременно видят
  одно и то же состояние;
- сервер без протокола v2: отказ с причиной.

**Уже построено (2026-12-14): экраны настоящими окнами.** Картинки плана
01 и 17 рисует код, а не набор на Pillow (вопрос разработчика через канал
тестеров: могут ли макеты быть самим ImGui):

- цели ImGui разделены: `openrts_imgui` (ядро + GLFW),
  `openrts_imgui_wgpu` (игра, окно сервера, редактор),
  `openrts_imgui_gl` (`openrts-arm`);
- `diagram/`: `openrts_diagram` читает схему станции из JSON5
  (`arm/demo/berezovo.layout.json5`, Берёзово, выгруженное из набора), а
  `openrts_diagram_ui` рисует её с живым состоянием на `ImDrawList`:
  секции, маршруты, пунктир очереди, стрелки во всех состояниях,
  микросветофоры с огнями, изостыки поперёк пути, номера поездов,
  перегоны, платформы, выбор мышью;
- `dispatch/`: окна пульта из `Console`: строка меню, строка команд, окно
  станции (панель, схема, ячейки перегонов, строка легенды), панель
  объекта, очередь маршрутов, журнал, строка состояния, легенда стрелки;
  тексты в `ui/src/text_dispatch.cpp`;
- `arm/`: `openrts-arm --demo 01` (или `17`) открывает сценку из
  `arm-demo/*.json5` рядом с программой в окне на OpenGL 3.3 (3.0, где
  больше нет), с раскладкой как на картинке; `--capture out.png
  [--size 1920x1080] [--no-caption]` пишет кадр и выходит; `--list`
  перечисляет сценки.

В сценках слова, которые читает диспетчер, по-русски, как их пришлёт
сервер. Остальные вкладки (парк, перегоны, карточка поезда, автоматика,
ответственные команды) пока называют картинку, где они показаны.
Сегодняшний пульт в `dispatch/` ещё не перенесён: это и вход на сервер —
то, что остаётся от этапа.

**Уже построено (2026-12-18): все листы и АРМ как тренажёр.**

- Каждый лист плана, 01–53 (кроме образца набора 00), — сценка
  `arm/demo/NN-*.json5`, нарисованная настоящими окнами:
  `openrts-arm --demo NN`. Содержимое окна — блоки, прочитанные из JSON5
  (`dispatch/blocks.hpp`: свойства, таблицы, карточки, плашки, меню,
  таймеры, схема с тем, что рисуется поверх неё); участок ДНЦ —
  `line.hpp`, ГИД — `graph.hpp`.
- Централизация — библиотека `signalling/` (`openrts_signalling`), без
  окон и без сети: инфраструктура, собранная из схем станций
  (`plan.hpp`), состояние, команды с причинами отказа, такт
  (`world.hpp`), канонический текст состояния и его хэш. Это объём этапов
  1 и 3, нужный для Берёзово и перегонов демо-участка Сосновка —
  Кедровая; ту же библиотеку на этапе 6 берёт сервер.
- Пульт говорит с ней через `signalling::Session` (`session.hpp`): один
  снимок, затем изменения, сверка зеркала, ответы, строки протокола,
  события ГИД, голосовые линии селектора, документы машинисту. Сервер
  даёт тот же интерфейс по сети; подключение к нему меняет транспорт и
  больше ничего.
- `openrts-arm` без аргументов — тренажёр: другая сторона сессии —
  `signalling/sim/` в том же процессе (участок из
  `arm/demo/sim-line.json5`, поезда, которые едут по светофорам,
  автоматика станций без управления, боты ДСП и ДНЦ, неисправности).
  Живые пульты — `dispatch/desk.hpp` (АРМ ДСП), `line_desk.hpp` (участок
  ДНЦ, ГИД, который пишет себя сам, селектор) и рабочее место, которое
  держит их вместе с окном самого тренажёра (`dispatch/workplace.hpp`):
  места, неисправности, поезда, записи.
- **Вторая линия тренажёра: участковая станция Кленовая** (19.12.2026;
  просили движенцы среди тестеров: станцию «потяжелее», для маневровой
  работы). `arm/demo/sim-yard.json5` — выдуманный участок Ольховая —
  Кленовая — Ивовая; его средняя станция,
  `arm/demo/klenovaya.layout.json5`, — участковая станция на 26 стрелок:
  два главных пути с двумя съездами в каждой горловине,
  приёмо-отправочные пути 3, 4, 5, 6, сортировочно-отправочные 7, 9, 11,
  вытяжка 13 в нечётной горловине (обслуживает пути 5, 7, 9, 11 и никакие
  другие), локомотивный тупик 8 (на пути 4 и 6), тупики грузового двора 15
  и 17 за чётной горловиной (с путей 5, 7, 9, 11). 172 маршрута: приём с
  каждой стороны на каждый из девяти путей, отправление с каждого,
  маневровые. Утро из файла: грузовые поезда со стоянкой четверть часа,
  пассажирские и пригородные, поезд 2003, сформированный на 9 пути (уходит,
  когда ДСП откроет Н9), и три маневровые единицы: М51 на вытяжке, М52 в
  грузовом дворе, М53 в тупике 8 (с шага 2 ещё восемь вагонов без
  локомотива, В1, на 17 пути). Это шаг 1 «станции потяжелее»: единицы
  ездят по маневровым светофорам так же, как М5 первой линии («Тренажёр» →
  «Поезда»: сменить направление, стоять), поэтому перестановка с 7 пути на
  11 — это Ч7 → 13, смена направления, М7 → 11. Вагоны, сцепка и расцепка
  — шаг 2 (через пункт ниже); команды составителю и сценарии с заданиями —
  следующие шаги. Бот-ДСП на Кленовой держит сквозные маршруты главных
  путей и ничего не отправляет с боковых (как и на первой линии): 2003 —
  поезд человека.
  - **Выбор линии.** «Файл» → «Учебная линия» перечисляет линии рядом с
    программой: файлы `sim-*.json5` папки `arm-demo` (не схемы,
    `*.layout.json5`), в которых есть `stations` и `scenario`, каждую по её
    `name` и `about` («Ольховая — Ивовая: участковая станция Кленовая
    (парки, вытяжка, тупики)»). Выбранная запускает свой сценарий; имя её
    файла хранится в папке раскладок окон (`trainer-line.txt`), и в
    следующий раз программа открывается с ней (задан `--line` — эта линия,
    запомненное не читается; снимок всегда начинается с первой линии).
    Своя линия — файл, положенный туда под таким именем.
  - **Записи.** Запись или снимок называют путевое развитие своей линии её
    хешем (`infra`), как и раньше: сделанные на другой линии тренажёра
    открываются вместе с этой линией — она находится среди перечисленных
    файлов по этому хешу. В формате файлов ничего не изменилось, а первая
    линия, её хеш (`99444ed0…`) и записи тестеров остались прежними.
  - **Тесты.** `openrts.signalling` (`test_yard`): таблица Кленовой
    (маршруты парков, вытяжки, тупиков, их упоры), перестановка единицы с 7
    пути на 11 через вытяжку с отказом в приёме на замкнутый путь на это
    время, отправление 2003 рукой человека, утро из файла с ботом на
    станции (все поезда уходят с участка, единицы остаются).
    `openrts.diagram`: три нарисованные вручную схемы (Берёзово, разъезд,
    Кленовая) в части пульта под схему на экране 1920 × 1080 не имеют
    текста поверх другого текста или поверх огней светофора
    (`diagram::count_labels`).
- **Тренажёр на реальном маршруте** (19.12.2026, зачаток). «Файл» →
  «Маршрут RTS…» (или `openrts-arm --route <папка маршрута>`, или
  `--root <папка игры> --route <имя>`) открывает маршрут игры как учебную
  линию без сервера и без промежуточного файла: программа читает базу
  путей и сигналы маршрута из папки игры и идёт тем же путём, что сервер с
  `--signalling-route` (`build_route_line` → `console_files` →
  `load_line`), в `arm/src/route_source.cpp`. Окно спрашивает папку игры
  (хранится в `rts-root.txt` папки раскладок), перечисляет её маршруты
  (папки в `ROUTES` с файлом `.tdb`), строит выбранный в отдельном потоке
  и затем спрашивает место: станцию, ДСП которой будет человек. Маршрут и
  место запоминаются (`rts-route.txt`), и программа, запущенная без
  параметров, открывает их снова; своя линия тренажёра, выбранная в
  «Учебная линия», возвращает это место себе. В папку игры ничего не
  записывается.
  - **Что работает.** Схема каждой станции — такая же, как у пульта на
    сервере, на ней таблица централизации (Кубань: 14 станций, 555
    стрелок, 1135 светофоров, 2678 маршрутов вместе с выездами за входной),
    маршруты рукой по тем же правилам, причины отказа, очередь, направления
    перегонов, ГИД. Человек сидит ДСП станции, выбранной в окне
    (`--seat <станция>` в командной строке; «Тренажёр» → «Моё место» меняет
    её), остальные станции ведёт автоматика. Поезда тренажёра тоже ездят: «Тренажёр» → «Поезда»
    ставит поезд на конец участка или на выбранную секцию, и он идёт по
    светофорам.
  - **Сколько это занимает.** Кубань на сборке тестеров: 2,2 с от нажатия
    до схемы (индекс файлов и база путей 1,3 с, станции 0,5 с, схемы 0,3 с,
    маршруты и тексты для пультов меньше 0,1 с). Кэш рядом с маршрутом не
    нужен. Тик всего маршрута стоит около 0,02 мс.
  - **Что программа для этого подключает.** `openrts_signalling_route`,
    `openrts_simulation` (база путей), `openrts_core` (файлы установки с её
    модами) в добавление к `openrts_formats`, которая уже была: без
    рендерера; с ними программа занимает 7,7 МБ.
  - **Расписание, скорости и уклоны** (19.12.2026; формат 3 записей,
    правила по-прежнему 12; всё — в `timetables.md`). У маршрута, открытого
    в тренажёре, теперь есть расписание (файл
    `timetables/<маршрут>.timetable.json5` в папке АРМ: поезда сценариев
    маршрута, остальное составлено по временам хода), его знаки скорости и
    высоты пути читаются в `signalling::LineProfile` рядом с
    инфраструктурой, а поезда сеанса едут как поезда: каждый — по силам
    своей категории и состава, под ограничениями на всей своей длине, с
    уклонами, по времени расписания. На ГИД — план, факт, прогноз и его
    тревоги; «Расписание» в карточке заполнено; «Вид» → «Данные маршрута»
    перечисляет, чего не хватает в данных маршрута. Расписания — отдельная
    библиотека (`openrts_timetables`), которая ничего не знает о
    централизации: тренажёр — один из её потребителей.
  - **Автоматика на целой линии** (только сценарии с `dynamics`). Маршрут
    задаётся поезду, которому он нужен, и не удерживается; поезд с
    технической стоянкой идёт на боковой путь, с которого есть выход
    дальше, остальные — на главный или, если он занят, на боковой;
    маршрутные светофоры большой станции открываются; направление
    однопутного перегона запрашивается для поезда, стоящего перед ним.
    Проходной светофор внутри границ станции, не относящийся ни к одному
    перегону (Краснодар-2, Ведмидивка на Кубани), не горит никогда: такой
    поезд идёт мимо него, а «Данные маршрута» его называют. У сценария без
    `dynamics` автоматика прежняя.
  - **Чего не хватает.** Автоматика не планирует наперёд (два длинных
    поезда могут запереть друг друга на малой станции); поезда появляются
    только там, где у линии открытый конец, или на пути станции;
    расписание правится в файле, а не в программе; запись, сделанная на
    маршруте, открывается, только пока открыт тот же маршрут (его нет
    среди линий «Учебная линия»), а сделанная с `dynamics` — только с теми
    же скоростями и уклонами. Хеш
    линии — тот же, что строит сервер, поэтому запись с сервера и запись
    отсюда называют одно и то же путевое развитие. **Перед переходом игры
    на новую систему пользователь проверяет АРМ с сервером по сети; до
    этого `--signalling-route` по умолчанию не включается.**
  - **Тест.** `openrts.content.signalling_route` (`trainer_on_route`):
    линия Кубани для пультов, отданная симулятору тренажёра, маршруты
    автоматики, собственный маршрут человека на Титаровке, по поезду с
    каждого конца линии через десять минут.
- **Вагоны в тренажёре** (19.12.2026; правила 12, формат 2 записей; шаг 2
  «станции потяжелее»). Поезд тренажёра состоит из локомотива и вагонов, а
  вагоны могут стоять на пути без локомотива.
  - **Из чего состоит поезд.** План поезда может считать вагоны
    (`cars: 41` — столько за локомотивом; `loco: false` — вагоны без
    локомотива, ставятся на секцию через `where`). Поезд, заданный одним
    куском, как раньше задавались все, пересчитывается, когда его впервые
    расцепляют: локомотив 20 м перед вагонами по 14 м; пригородный поезд и
    маневровая единица, заданные одним куском, не расцепляются (МВПС,
    одиночный локомотив). Движок хранит число вагонов, их общую длину и
    то, сколько их стоит перед локомотивом по ходу (`cars`, `cars_mm`,
    `ahead` у `sim::Train`): после смены направления поезд, который
    тянул, толкает. Вагоны могут быть с обеих сторон локомотива.
  - **Расцепка.** «Тренажёр» → «Поезда», поезд выбран, часть «Вагоны»:
    состав словами слева направо, как на схеме («10 ваг. — локомотив»),
    сколько вагонов оставить, «Отцепить N слева» и «Отцепить N справа».
    Поезд должен стоять; вагоны берутся с этого конца не дальше
    локомотива (больше, чем есть, или вагоны с конца самого локомотива —
    строка в протоколе, ничего не делается). Они остаются на месте
    вагонами без локомотива с именем «В1», «В2», …: на схеме табличка
    маневрового цвета без стрелки, в списке «10 ваг. без лок.». Таблички
    нескольких поездов одной секции стоят рядом, слева направо так, как
    поезда стоят на пути (тренажёр сообщает пульту, где каждый; раньше
    они рисовались одна поверх другой в середине секции).
    Централизация видит их как занятую секцию, как любой поезд; ГИД не
    рисует им нитку, автоматика никуда их не отправляет, и команд для
    них нет, кроме «Убрать».
  - **Остановка перед тем, что стоит на пути** (правила 12). Поезд ищет на
    своём пути тело другого поезда — по положению стрелок и не дальше
    места, где он и так остановился бы (закрытый сигнал, конец его
    маневрового маршрута, упор), — и останавливается за 10 м до него. При
    правилах 1–11 он проезжал насквозь: маневровый состав, отправленный
    на занятый путь (правила 10 такой маршрут замыкают), вставал внутри
    вагонов. Тело, внутри которого голова уже находится, его не держит,
    поэтому два поезда старого снимка, стоящие один в другом, расходятся
    как раньше.
  - **Прицепка.** «Прицепка: подъехать и сцепиться» (пока она включена,
    кнопка называется «Прицепка: отменить», а в списке написано
    «прицепка») делает местом остановки сами вагоны: поезд подъезжает к
    ним, и два становятся одним поездом, вагоны перед локомотивом; в
    протоколе — «поезд М51 сцеплен с вагонами В1: в составе теперь 10
    ваг.». Её можно включить до задания маршрута: тогда состав сцепится,
    как только доедет. Забираются только вагоны без локомотива: перед
    поездом со своим локомотивом состав останавливается, и протокол
    говорит почему. Чтобы забрать вагоны, которые поезд только что
    оставил позади, его сначала разворачивают.
  - **Движение с вагонами.** С этого момента вагоны — это длина поезда:
    те же маневровые маршруты, та же остановка хвостом в 3 м за
    маневровым светофором, то же размыкание секций за хвостом. Работа из
    теста на Кленовой: 2003 оставляет десять вагонов на 9 пути и уходит;
    М51 приходит с вытяжки по М7 → 9 (маневровый маршрут на занятый
    путь), останавливается за 10 м до них, сцепляется, меняет
    направление, вытягивает их на вытяжку (Ч9 → 13), меняет направление,
    осаживает на 11 путь (М7 → 11), оставляет их там и возвращается.
  - **Новые вагоны.** В «Новом поезде» есть «вагоны без локомотива (на
    выбранной секции)»: стоящие вагоны ставятся на секцию, выбранную на
    схеме.
  - **Длина нового поезда** ставится по выбранному виду: пассажирский и
    грузовой 400 м, пригородный 220, маневровый 20 (один локомотив;
    2026-12-23, тестеры: маневровый с длиной грузового 400 м встал в конце
    тупика 277 м, заняв его стрелки).
  - **Файлы.** В записи — действия `uncouple` и `couple`, в снимке —
    вагоны поездов; файл без них байт в байт тот же, что был, а номер
    формата — 2, чтобы более старая программа отклоняла файл с вагонами
    словами (docs/signalling-recordings.md, «Версии»). Первая линия, её
    хэш и записи из тестов — как были: семь записей программы и час
    живой работы тестера на Берёзове (`08-tester-hour.json5`,
    двенадцатая сборка, правила 11) при правилах 12 кончаются теми же
    состояниями.
  - **Приказ машинисту и доклады составителя** (шаг 3 «станции
    потяжелее»). «Приказ машинисту» в том же списке: «Проехать N ваг. и
    встать» — поезд проезжает столько длин вагона в свою сторону (длина
    своих вагонов, 14 м для одиночного локомотива), насколько позволяют
    сигналы и то, что стоит на пути, и встаёт задержанным («задержан
    тренажёром»; дальше его двигает «Отпустить» или новый приказ); в
    списке видно «приказ: ещё 42 м», кнопка «Приказ: отменить (осталось
    42 м)» его снимает. Это и есть «осадить на пять вагонов»: развернуть
    поезд, задать маршрут, дать приказ. В протокол идут доклады, которые
    ДСП слышит по радио: «поезд М51 остановился перед вагонами В1: до
    них 10 м» (или «перед поездом …»), когда поезд встаёт перед чужим
    телом, «поезд М51 проехал, сколько было сказано, и стоит», когда
    приказ выполнен, и строка о сцепке выше. Приказ — действие `order`
    записи (номер поезда и `cars`; 0 снимает его) и `order` у поезда в
    снимке.
  - **Сценарии с заданиями** (шаг 4 «станции потяжелее»). Сценарий может
    перечислить, что человека просят сделать: `tasks` рядом с `trains`, у
    каждого — `text` и то, что должно выполняться, всё в один момент:
    `cars: {on, count}` — столько вагонов без локомотива стоят всей
    длиной на секции; `gone` — поезда с этим номером нет на линии и он
    не ожидается; `free` — секция свободна; `train: {number, on}` — поезд
    стоит всей длиной на секции; `by` — время, к которому просят
    («08:40»); `after` — задание считается только после того, как
    выполнено задание с этим номером («вернуть М51 на вытяжку, когда
    вагоны переставлены»: единица стоит там и в начале). Тренажёр
    смотрит на них после каждого такта и отмечает задание выполненным
    один раз, с тактом; задания и их такты — часть его состояния (снимок
    их хранит, сценарий записи их содержит), там, где заданий нет, они
    опускаются. Окно «Тренажёр» первым показывает «Задания: выполнено 1
    из 5»: текст каждого задания, зелёный, когда оно выполнено
    («выполнено в 08:11:25»), жёлтый, когда выполнено после срока («позже
    срока (к 08:40:00)»), до того — «не выполнено; срок — к 08:40:00»; в
    протоколе — «Тренажёр: задание 1 выполнено: …». В утре Кленовой их
    пять: отправить 2003, оставив десять его вагонов, переставить их на
    11 путь через вытяжку к 08:40, вернуть М51 на вытяжку, убрать восемь
    вагонов с 17 пути на 7, пропустить все поезда утра. Оценок нет, и
    сессию ничто не заканчивает: задания говорят, в чём работа и когда
    она сделана.
  - **Чего пока нет.** Приказы — список тренажёра, а не радио: поезду
    нельзя сказать «вытянуть за М7» одним словом (это делают его маршрут
    и правило хвоста в 3 м за светофором), и сам он ничего не
    запрашивает. У вагонов нет номеров, грузов и назначений, поэтому
    задание считает вагоны на пути, а не то, какие это вагоны. Отметки
    об опоздании поезда по расписанию у заданий нет (это показывает
    ГИД). Поезду нельзя приказать взять поезд со своим локомотивом
    (второй локомотив, толкач).
  - **Тесты.** `openrts.signalling` (`test_cars`): работа выше с её
    отказами, вагоны глазами централизации, снимок с вагонами,
    восстановленный в то же состояние, сессия, сохранённая записью
    формата 2 и доигранная до её хэша, поезд со своим локомотивом не
    забирается, приказ на пять вагонов, выполненный с точностью 0,3 м и
    доложенный, снятый приказ, снимок с приказом в работе, четыре
    задания, выполненные в порядке работы (одно с опозданием, одно ждёт
    другого) и дошедшие до пульта; тест версий
    читает файл формата 1 с пометкой и доигрывает его до хэша.
- **Один маршрут дважды** (правила 3, 18.12.2026). Маршрут, запрошенный
  снова, пока его экземпляр ждёт в очереди, получает отказ («маршрут Ч6 →
  Сосновка уже в очереди», `route_already_queued`); уже заданный
  отклоняется как раньше («маршрут … уже задан от светофора …»). При
  правилах 1 и 2 он вставал в очередь второй раз: поезд уходил по
  первому, второй тут же замыкался и открывал светофор пустому пути,
  держа горловину (нашли тестеры). Следующий экземпляр автодействия
  создаёт сама централизация, его это не касается.
- **Маневровое движение кончается там же, где маршрут** (правила 4,
  18.12.2026; `signalling/sim/simulator.cpp`, `shunting_way`).
  Маневровый состав тренажёра входит в секцию, только если она замкнута
  в маневровом маршруте или это путь либо секция, куда этот маршрут
  ведёт, и никогда — в секцию перегона: где в конце маршрута нет своего
  светофора (Ч5 → НП: участок за входным), он встаёт за 15 м до стыка,
  в пределах станции. Раньше он шёл до светофора, обращённого к нему: за
  Н на перегон, навстречу поезду (нашли тестеры). Тупики и пути — как
  были: у конца, у светофора, обращённого к составу.
- **В сторону перегона маневровый маршрут кончается за маневровым
  светофором** (правила 5, 18.12.2026; `signalling/src/plan.cpp`,
  `adjoins_stretch`). Диспетчеры среди тестеров: маневровый маршрут до
  входного (за последний маневровый светофор, до границы станции) не
  задаётся; где у НП или ЧП маневрового светофора нет, его ставят;
  занятый перегон маршруту не мешает, машинист не выезжает за границу
  станции. Таблица выводится одним правилом, без списка исключений.
  Обход маневрового маршрута, дошедший до путевой секции, которая без
  стрелок ведёт к блок-участку (участок перед входным), даёт маршрут,
  только если у внутреннего конца этой секции стоит светофор, от
  которого начинаются маневровые маршруты, обращённый внутрь станции, —
  тот, по которому состав вернётся. Такой маршрут замыкает горловину,
  ведёт на эту секцию (`destination`), помечен `Route::behind_signal`,
  назван по светофору («Ч5 → за М3») и задаётся по нему: команда,
  которая называет концом секцию, маршрута не находит («нет маршрута от
  Ч5 до НП», `no_path`), а пульт не подсвечивает секцию как конец и не
  принимает щелчок по ней (в полосе написано, по какому светофору
  щёлкнуть). Перегон и участок приближения не проверяются: маршрут
  задаётся и при поезде перед входным, а состав встаёт за 15 м до
  границы (правила 4). Станциям тренажёра поставлены недостающие
  светофоры: в Берёзово М3 (НП) и М6 (ЧП) рядом с М1 (НДП) и М2 (ЧДП);
  на малых станциях М1 (НДП), М3 (НП), М2 (ЧДП), М4 (ЧП). Настоящая
  станция (этап 1), у которой на границе горловины нет маневрового
  светофора, маневрового маршрута в сторону этого перегона не получает.
- **Маневровый состав встаёт сразу за светофором, который вернёт его
  обратно** (правила 7, 19.12.2026; `signalling/sim/simulator.cpp`,
  `back_signal`, `clearing`). Тестеры отправили М5 за М3 и нажали
  «Стоять», как только его метка встала на НП: состав длиной 40 м
  остановился сразу, голова в 37 м за светофором, а 3 м хвоста ещё перед
  ним, на 1СП. «Развернуть» после этого ставило голову на 1СП, перед М3;
  маршрут Ч5 → за М3 оставался «занят поездом», и маршрут от М3 задать
  было нельзя. Сам состав ехал бы дальше, до 15 м перед дальним стыком
  секции, у входного, ещё секунд десять, и ничто не говорило диспетчеру,
  что он ещё не весь за светофором. Теперь маневровый состав, чей путь
  кончается на секции, куда он въехал мимо обращённого назад маневрового
  светофора (не на станционном пути), встаёт сразу за этим светофором,
  хвост в 3 м за стыком; состав длиннее секции встаёт как раньше, за 2 м
  до дальнего стыка. А «Стоять», нажатое, когда голова уже за этим
  светофором, но до своего места состав не дошёл, не останавливает его
  поперёк стыка: состав дотягивает до места и встаёт, а в протоколе об
  этом строка («поезд М5 встанет за светофором М3: его хвост ещё перед
  светофором»). Во всех остальных местах «Стоять» останавливает поезд
  сразу, как и раньше. `openrts_signalling_replay --train <номер или
  id>` печатает, где голова и хвост поезда, при каждой остановке,
  трогании и развороте: этим и нашли причину.
- **Показания — по РУ-56-2018** (правила 7, 19.12.2026;
  `signalling/src/world.cpp`, `World::Impl::aspect`). Показания
  централизации сверены с «Руководящими указаниями по применению
  светофорной сигнализации в ОАО „РЖД“» (страницы ниже — самого
  документа). Что совпало: приём на главный путь — один жёлтый, пропуск
  по нему — зелёный, приём на боковой — два жёлтых, пропуск по боковому
  — два жёлтых, верхний мигающий (с. 13); маневровые лунно-белый и синий,
  пригласительный — мигающий лунно-белый на той же лампе (9.3, с. 11).
  Что изменено:
  - отправление на неправильный путь там, где поезд идёт по сигналам
    локомотивного светофора (проходных светофоров в эту сторону нет),
    показывает лунно-белый рядом с основным показанием: один жёлтый и
    лунно-белый при одном свободном блок-участке, зелёный и лунно-белый
    при двух и более, два жёлтых (верхний мигающий при двух свободных)
    и лунно-белый — с главного пути по стрелке на отклонение (3.2.4,
    с. 7; чертежи на с. 14, 21, 66). Раньше показывались показания
    правильного пути. Где на этом пути в маршруте стоят проходные
    светофоры в обе стороны (двусторонняя автоблокировка с мачтами,
    с. 24, 57), выходной показывает обычные показания; маршрутные
    указатели с этих страниц не моделируются;
  - выходной светофор бокового пути показывает один жёлтый или зелёный
    и тогда, когда его маршрут идёт по стрелке на отклонение (с. 13,
    21). Раньше — два жёлтых. Главный путь — тот, чей номер записан
    римской цифрой (I, II, IА); выходной с главного пути на отклонение
    по-прежнему показывает два жёлтых, верхний мигающий при двух
    свободных блок-участках;
  - светофор, открытый по прямой, у которого следующий светофор открыт
    двумя жёлтыми, показывает один жёлтый мигающий: входной перед
    выходным главного пути, открытым на отклонение, и проходной перед
    входным, открытым на боковой путь (с. 13). Раньше — зелёный;
  - пригласительный для отправления на неправильный путь не подаётся
    (3.2.4, с. 7; 9.2, с. 11; чертёж на с. 32): команда отклоняется с
    причиной.

  Оставлено как есть, на решение тех, кто знает правила: входной перед
  выходным, открытым на неправильный путь (примечание документа к с. 14
  и 21 ждёт изменения ПТЭ; здесь он показывает то же, что перед любым
  другим выходным); прежние показания, которые разрешено
  сохранять в действующих устройствах (3.1.4, 3.2.5, с. 7). Где перегон
  в один блок-участок (с. 33, случай 1), выходной стоит прямо перед
  входным соседней станции, и то же правило даёт показания этой
  страницы: один жёлтый перед закрытым, жёлтый мигающий перед открытым
  двумя жёлтыми (и у выходного бокового пути: Н3, Н5 там), зелёный перед
  открытым по прямой. На учебной линии таких перегонов нет (на каждом
  пять блок-участков и больше), поэтому там выходной жёлтый мигающий не
  показывает никогда, и теста на этот случай нет. Светофор, который может
  показать два жёлтых, рисуется с двумя жёлтыми линзами (`lenses_shown`:
  вторая — под красной, если в собственном наборе светофора она одна, а
  какой-то его маршрут показывает два жёлтых, `two_yellows`; с. 13: у
  выходных главных путей Н1 и Н2 их две, у выходного бокового Н3 —
  одна). До 19.12.2026 выходной главного пути рисовался с четырьмя
  линзами своего вида, и его «два жёлтых, верхний мигающий» выглядели
  как один жёлтый мигающий — показание, которого у выходных нет:
  движенцы среди тестеров сообщили о нём как о жёлтом мигающем на
  выходных. Состояние централизации было верным и не менялось (новой
  версии правил нет). Тест задаёт каждое отправление учебной линии с
  бокового пути на правильный путь: зелёный при двух и более свободных
  блок-участках, один жёлтый при одном, и зелёный также при входном
  соседней станции, открытом на боковой путь. В игре
  мачта показывает то, что показывают сигнальные скрипты самого
  маршрута: сервер открывает и закрывает светофор, а показание выше —
  то, что видят пульты.
- **Маршрут приёма по ПТЭ и ИДП: сверено** (19.12.2026;
  `test_reception_rule`). Движенцы среди тестеров назвали базовое
  правило: для приготовления маршрута приёма стрелки должны стоять в
  нужном положении и иметь контроль, а путь приёма и все участки
  маршрута должны быть свободны. Код сверен с ним, поменялось одно — в
  отправлении (ниже). Поездной маршрут (приёма или отправления), у которого путь
  приёма или любая секция заняты, не замыкается, и сигнал не
  открывается (`World::Impl::check`, `section_occupied`); на занятый
  путь поезд принимается только пригласительным. Стрелка без контроля
  отказывает маршруту при любых правилах (`switch_no_control`, в очередь
  не ставится). Сигнал замкнутого маршрута открывается, только когда
  каждая его стрелка, охранные тоже, стоит в своём положении с контролем
  и все секции свободны (`may_open`), и закрывается, если что-то из
  этого пропало при открытом сигнале. Такой маршрут, заданный с
  пульта, получает отказ при любых правилах, и от него ничего не
  остаётся; собственный маршрут сервера ждёт в очереди, ничего не
  замыкая и не переводя (правила 11, следующий пункт). У отправления с
  правил 10 есть ещё одно условие: свободен первый блок-участок за
  выходным (`block_occupied`). При занятом маршрут не замыкается вовсе
  (движенцы среди тестеров: «не должен замыкаться»): с пульта — отказ,
  у сервера — очередь; раньше маршрут замыкался, а сигнал ждал
  закрытым. Пригласительный на выходном подаётся как раньше. Шесть
  записей из тестов кончаются так же.
- **Очередь — для того, что никто не задаёт рукой** (правила 11,
  19.12.2026; решение пользователя после того, как движенцы среди
  тестеров попросили обойтись здесь без упрощения). Маршрут, заданный с
  пульта — ДСП или ДНЦ, в тренажёре и на сервере, — который нельзя
  замкнуть сразу, получает отказ с причиной при любых правилах
  (`World::Impl::handle`, `by_hand`): занятая секция, маршрут, который
  её держит, направление перегона, первый блок-участок. От него ничего
  не остаётся; диспетчер задаёт его снова, когда препятствие ушло.
  Очередь (`Phase::waiting`) оставлена для четырёх вещей: собственные
  маршруты сервера (пути его поездов, маршрут игрока с карты, мода,
  консоли сервера: команды `Role::server`), автоматика станции
  (`Role::automation`; автоматика тренажёра задаёт только то, что
  замыкается сразу), автодействие (следующий экземпляр серии создаётся
  ждущим, когда поезд использовал предыдущий) и «Выезд за входной»,
  пока он ждёт согласий. Они ждут и при «Профессиональных» правилах
  (раньше маршрут сервера там получал отказ). Для маршрута, который
  ждёт:
  - он не замыкает ни секций, ни стрелок, не переводит стрелок и не
    открывает сигналов; он не держит вообще ничего: другой маршрут можно
    задать мимо него, в том числе от того же светофора, и тогда он ждёт
    и его (тот же маршрут, заданный сервером второй раз, получает отказ
    «уже в очереди»);
  - перед замыканием заново проверяются все условия приготовления
    маршрута, той же проверкой, что и у команды (`retry_waiting`,
    `check`): контроль и блокировки стрелок, свободность пути приёма и
    каждой секции, враждебные маршруты, направление перегона и первый
    блок-участок у отправления; каждый такт, маршруты очереди — в
    порядке, в каком их задали;
  - окно очереди говорит, кто его поставил, в столбце «Поставил»:
    «Автодействие», «автоматика станции Берёзово», «сервер: поезд №
    2001», «игрок Иван с карты (поезд № 2001)», «карта сервера»,
    «консоль сервера», «мод … (маршрут № 3 без поезда)», «Выезд за
    входной». Слова сервера идут вместе с маршрутом: `SetRoute::source`
    становится `RouteInstance::source` (сохраняется только из команды
    сервера; присланное пультом отбрасывается). Заполняет его хозяин
    линии настоящего маршрута (`way_source`); кто попросил сервер, он
    узнаёт из `GameServer::RouteOrigin` — объекта, который живёт вокруг
    вызовов, задающих маршрут: сообщение игрока с его карты, окно карты
    и консоль самого сервера, `track.route` мода. Участок, который
    сервер прокладывает позже сам, — сервера;
  - убирает его тот, кто управляет станцией («Убрать из очереди»,
    `CancelRoute`): её ДСП или ДНЦ, если станция на диспетчерском
    управлении; ДСП другой станции и ДНЦ над станцией ДСП получают отказ
    (`not_your_station`). Сам сервер тот же путь заново не задаёт; это
    делает следующий запрос поезда.

  По проводу: `source` — новое слово состояния, уровень пультов 4
  (`session.hpp`). Пульту прежней сборки сервер шлёт маршруты без него и
  хеш такого состояния. Такой пульт на новом сервере получает отказ там,
  где его собственный предпросмотр ещё пишет «встал бы в очередь»; новый
  пульт на прежнем сервере показывает маршрут, вставший там в очередь,
  как раньше. В тренажёре правила называются «Игровые» (стрелка
  переводится 1 с) и «Профессиональные» (стрелка переводится 3 с):
  время перевода стрелки — единственное оставшееся отличие. Предпросмотр
  маршрута на пульте при любых правилах пишет «Сейчас был бы отказ».
  Проверки: `test_queue_rules`, `test_refusals`, `test_direction`,
  `test_reception_rule` (`tests/signalling_test.cpp`); что изменилось в
  записях из тестов — в signalling-recordings.md.
- **Поезд по неправильному пути принимается заранее** (правила 13,
  20.12.2026; запрос 2026-12-20-2; `Simulator::automation`,
  `coming_by_wrong_track`; `test_wrong_track_reception`). На сетевом
  мероприятии 19.12.2026 тестеры отправили поезд по неправильному пути
  двухпутного перегона (Томусинская — Тальжино, путь II, Новокузнецк),
  а следующую станцию вела автоматика сервера: порой у поезда при
  свободном перегоне не было «зелёного» на АЛСН, и диспетчеру
  приходилось вручную рисовать ему маршрут до входного следующей
  станции. Причина: у пути перегона проходные светофоры стоят только
  для его правильного направления; другое направление идёт по АЛСН
  (границы, которые линия ставит там, где мачты нет), а в игре АЛСН
  читает следующий светофор, обращённый к поезду, — на неправильном
  пути это входной с неправильного пути следующей станции (НД, ЧД), за
  несколько километров. Автоматика задавала там приём только поезду на
  участке приближения светофора (два последних блок-участка — правило
  для несквозного маршрута), поэтому до этих двух блок-участков поезд
  видел впереди закрытый светофор; путь, нарисованный вручную до этого
  светофора, запрашивал приём сразу. «Порой»: когда приём уже кто-то
  задал или поезд дошёл до последних двух блок-участков, «зелёный» у
  него был. При правилах 13 автоматика принимает на входной с
  неправильного пути поезд, который стоит на любом блок-участке этого
  пути и идёт в её сторону, и поезд, отправление которого на этот путь
  задано на соседней станции (в момент отправления); не маневровый
  состав и не тогда, когда за светофор выпущено передвижение («Выезд за
  входной»). Её собственное сквозное отправление на автодействии на
  этот путь (заданное, пока путь был повёрнут в её сторону), к которому
  поезд ещё не подошёл, уступает такому поезду, как уступает смене
  направления, и на путь, по которому идёт встречный поезд, она
  отправлений не задаёт. Итог записи меняется только там, где такой
  приём задан раньше (signalling-recordings.md, «Правила 13»). Те же
  тестеры видели, что автоматика принимающей станции запрашивает
  повёрнутый путь обратно примерно через секунду после смены
  направления, ещё до того, как отправляющий ДСП задал отправление:
  запрос стоял у него на пульте (мигает «Дача согласия») и при отказе
  повторялся каждую минуту. Разработчик решил это в тот же день —
  правила 14, ниже.
- **Направление запрашивается только для поезда** (правила 14,
  20.12.2026; решение разработчика; `Simulator::automation`:
  `may_ask`, `waits`, `hand_holds`, `note_hand`;
  `test_ask_back_for_a_train`, `test_single_track_turns`). При правилах
  1–13 автоматика станции запрашивала повёрнутый путь своего перегона
  обратно в правильное направление, как только путь освобождался,
  нужен он поезду или нет. Теперь:
  - она запрашивает направление пути только для своего поезда, который
    ждёт отправления на этот путь: поезд (не маневровый) за выходным
    светофором станции, идущий в его сторону, маршрут от этого
    светофора не задан, а у светофора есть отправление на этот путь,
    которое автоматика задаёт сама (по правильному пути; на целой линии
    и на однопутный перегон). Движущийся поезд считается, как только он
    за светофором. Путь, который никому не нужен, сохраняет то
    направление, которое ему дали;
  - никогда, пока по этому пути стоит запрос или направление меняется,
    и только когда на пути нет поезда и на него не задано отправление;
    сама смена — обычная `ChangeDirection`, её проверяет централизация,
    как любую (согласие станции, которая отправляет сейчас; сама, если
    ею никто не управляет);
  - слово человека в силе. После того как ДСП, ДНЦ или сервер (путь
    игрока) сменил направление пути, автоматика ничего по этому пути не
    запрашивает 5 минут или пока по пути не прошёл поезд и не ушёл с
    него — что раньше (`hand_hold`). После того как человек отказал в
    согласии на её запрос, она запрашивает снова не раньше чем через 5
    минут (`refusal_hold`; правила 11–13 — через минуту) и только если
    её поезд всё ещё ждёт. Команда, на которую централизация ответила
    отказом, ничего не удерживает. Маршрут человека на путь занимает
    его, поэтому, пока он задан, ничего не запрашивается; на станции,
    которой управляет человек, автоматика не делает ничего;
  - если поезда ждут с обеих сторон пути, по которому ходят в обе
    стороны (однопутный перегон целой линии, обе станции ведёт
    автоматика), первым идёт тот, кто ждал дольше, когда путь
    освободится: другая сторона не задаёт отправлений на этот путь, пока
    там ждёт поезд, ждущий дольше, а запрашивающая сторона запрашивает,
    только если её поезд ждал не меньше. При равенстве первым идёт
    правильное направление пути. На двухпутном перегоне поезда другого
    направления идут по неправильному пути, а его автоматика не задаёт
    никогда, поэтому там решает человек на другой станции своим
    согласием.
  Кто с какого момента ждёт и удержания — состояние тренажёра (в его
  каноническом виде: `waits`, `hand_holds`), поэтому их несут запись и
  снимок. На линии тренажёра перегоны только двухпутные; однопутный
  перегон теста — раскладка разъезда, у перегонов которой убран II
  путь.
- **Маневровый маршрут замыкает свою конечную секцию** (правила 9 и 10,
  19.12.2026; `Route::locks_destination`, `Route::tail` находит
  `Infrastructure::finish`; `World::Impl::lock`, `release`). Раньше
  маневровый маршрут замыкал только горловину: секция, на которую
  подаётся состав (путь станции, тупик, участок за маневровым светофором
  на границе горловины), не замыкалась никогда и полосы не имела
  (движенцы среди тестеров: должна замыкаться — в тупике 7 Берёзова и в
  любом маневровом маршруте). Теперь эта секция замыкается вместе с
  секциями маршрута, если свободна, и полоса на схеме идёт до её
  дальнего конца: до выходного светофора пути, до упора тупика, до
  входного за «за М1». Размыкается она вместе с последней секцией
  горловины: когда состав целиком ушёл из горловины на неё, либо при
  отмене или искусственном размыкании маршрута. На занятую секцию
  маршрут задаётся как раньше (состав подаётся на занятый путь), и с
  правил 10 она замыкается тоже (движенцы среди тестеров: «на занятый
  путь с замыканием пути»; при правилах 9 занятая оставалась
  незамкнутой): размыкается так же, оставаясь занятой. Маршрут, который
  кончается у маневрового
  светофора навстречу составу, имеет эту секцию среди своих и замыкал её
  и раньше. Поездные маршруты — как были, пути «Выезда за входной» тоже.
  Что из этого следует: пока такой маршрут стоит, приём на этот путь и
  второй маневровый на него из другой горловины не задаются (враждебный
  маршрут: с пульта — отказ, собственные маршруты сервера ждут в
  очереди), пока первый состав не встанет на путь; а за
  светофором на границе горловины эта секция — первая в маршрутах приёма
  по входному, и они ждут так же. Инфраструктура и её хеш прежние (хвост
  находится по пути, в файл не пишется). Учебная линия: 56 маршрутов на
  путь, 54 за светофор, между маневровыми светофорами ни одного; Кубань:
  1 092, 251 и 135. Из шести записей тестов такие маршруты задают две, и
  их концы отличаются только счётчиками изменений секций (правила 9);
  при правилах 10 все шесть кончаются так же, как при правилах 9.
- **Пригласительный на выходном — только на двухпутный перегон с
  автоблокировкой** (правила 8, 19.12.2026; РУ-56-2018, 9.2, с. 11;
  `World::Impl::invitation_out`). Пригласительный на выходном светофоре
  есть там, где у перегона, на который он ведёт, два пути или больше и
  на этом пути автоблокировка — с мачтами или только по локомотивному
  светофору (АЛСО): между станциями на нём стоит граница блок-участка.
  На однопутный перегон и на перегон без границы блок-участка между
  станциями (полуавтоматическая блокировка) команда отклоняется с
  причиной (`invitation_no_block`: «пригласительный на выходном … не
  подаётся: он бывает только на двухпутном перегоне с автоблокировкой
  (или АЛСО)…»). Перегон, уходящий за край участка (без станции на
  другом конце), судится только по числу путей: какая на нём
  блокировка, участок не говорит. Пригласительный на входном — как был.
  На учебной линии и на Кубани нет ни отправления по пригласительному
  на однопутный перегон в записях, ни полуавтоматической блокировки,
  поэтому шесть записей из тестов при правилах 8 кончаются так же.
  Что сказали движенцы среди тестеров — записано как требования к
  тому, что будет позже:
  - Тимашевская — Староминская на Кубани без мачт, поезда идут там по
    локомотивному светофору (АЛСО), на выходных добавляется
    лунно-белый: данные маршрута верны, и централизация показывает
    именно так (правила 7);
  - на полуавтоматической блокировке поезд отправляется по выходному
    светофору с блокировкой, как везде. Письменное разрешение (бланк
    ф. ДУ-50) — при неисправности: блок-сигнал получить нельзя или
    выходной не открывается. Тогда стрелки для отправления замыкают
    маневровым маршрутом до входного светофора, чтобы их никто не
    перевёл. Значит, маневровый маршрут до входного верен только как
    часть этого случая, вместе с бланками; он не сделан, и правила 5
    остаются (маневровых маршрутов в сторону перегона нет там, где нет
    маневрового светофора, возвращающего состав). Когда появятся
    бланки: бланк ДУ-50 для отправления при закрытом выходном и вместе
    с ним замыкание пути отправления таким маршрутом;
  - про изменение п. 16 приложения 3 ПТЭ (входной перед выходным,
    открытым на неправильный путь) ответа пока нет: оставлено как есть.
- **Обратный путь ДНЦ.** У схемы станции, открытой с участка двойным
  щелчком, в панели есть «← Участок (Backspace)»: кнопка или клавиша
  снова показывает вкладку участка.
- **Кнопка выбирает, она же подтверждает.** Кнопка команды в окне
  объекта или под очередью только выбирает команду; после этого на ней
  написано «Подтвердить: Отмена маршрута Ч6 → Сосновка (или ПКМ на
  схеме)», и второе нажатие подтверждает, как ПКМ на схеме и
  «Подтвердить» в полосе над схемой. Команда, данная, пока время стоит,
  так и подписана в полосе и в окне объекта («команда дана, но время
  стоит — выполнится после «Продолжить»»).
- Постоянный тик 0,1 с без часов компьютера: пауза, ×1–×10, шаг. Записи и
  снимки, их версии и записи как тесты:
  [signalling-recordings.md](signalling-recordings.md).

**Что тренажёр принимает как допущения.** Там, где план молчит, модель
следует обычной практике ЭЦ и МПЦ; каждое из этого — допущение, которое
должны подтвердить диспетчеры среди тестеров:

- маршрут отменяется за 4 с, когда участок приближения свободен, за
  3 мин (поездной) или 1 мин (маневровый), когда занят; искусственное
  размыкание идёт 3 мин или 1 мин по роду маршрута, замкнувшего секцию;
- пригласительный — ответственная команда; огонь горит, пока на схеме
  удерживается правая кнопка, и гаснет, когда голова поезда проследует
  светофор или кнопку отпустят; дальше поезд идёт медленно до следующего
  светофора;
- стрелка переводится 1 с («Игровые») или 3 с («Профессиональные», две
  стрелки съезда по очереди); маршрут с пульта, который нельзя задать
  сразу, получает отказ при любых правилах (правила 11; очередь — для
  собственных маршрутов сервера, автоматики и автодействия);
- направление перегона запрашивает станция, которая хочет отправлять;
  станция, которая отправляет сейчас, даёт согласие (сама, если ею никто
  не управляет); лампы мигают 6 с. Маршрут отправления на автодействии, к
  которому ещё не подошёл поезд, уступает смене направления; любой другой
  маршрут на перегон даёт отказ;
- станцию без управления ведёт автоматика сервера: сквозные маршруты
  главных путей на автодействии, любой другой маршрут — когда поезд
  подошёл к светофору (приём по неправильному пути — как только поезд
  на этом пути или отправлен на него: правила 13), и запрос направления
  перегона для своего поезда, который ждёт отправления на этот путь
  (правила 14: не тогда, когда в силе смена направления или отказ
  человека);
- без ДНЦ на участке на запрос управления от ДСП сервер сразу отвечает
  распоряжением; станция переходит, когда ДСП его принимает;
- перегорела лампа разрешающего огня — светофор не открывается;
  перегорела красная — закрытый светофор погашен, а проходной перед ним
  показывает красный;
- стрелка без контроля положения или взрезанная поездом не даёт задать
  через себя маршрут, а открытый через неё сигнал закрывается; взрез
  остаётся, пока стрелку не «отремонтируют» из окна тренажёра;
- ложная занятость закрывает сигнал маршрута, в котором она лежит;
  маршрут остаётся замкнутым и разбирается искусственным размыканием;
- подтверждение ответственной команды действует 30 с; счётчик ведётся по
  станции и по виду команды;
- поезда держат свою скорость, останавливаются у закрытого светофора без
  проезда, а поезд в маневровом режиме слушается маневровых светофоров.

**Окна.** Расположение хранится между запусками в папке пользователя
(`arm/layout-1-dsp.ini`, `layout-1-dnc.ini`): у места ДСП и у места ДНЦ
окна разные, поэтому у каждого своё, оно читается, когда место занято;
«Вид» › «Расставить окна заново» возвращает обычное. Маршрут под
пригласительный стоит жёлтой полосой, цветом маневрового (диспетчер,
лист 09): легенда называет оба, а под светофором подпись говорит, горит
ли огонь и сколько держится ПКМ. У журнала селектора колонки листов 52 и
53: когда, кто, что, сколько длилось.

**Ещё не построено** (тренажёр говорит об этом там, где это важно):
вариантные маршруты («В…»: на демо-участке их нет), «Выше / Ниже /
Держать» в очереди, сдача станции её ДСП, приказы и бланки машинистам
(типы и заглушка есть в `session.hpp`), план и прогноз на ГИД, сам голос
(собеседник в селекторе — бот) и перенос сегодняшнего пульта в
`dispatch/`.

### Этап 4б: АРМ в браузере (позже, если попросят)

**Строит.** АРМ, собранный Emscripten (WebGL 2), отдаётся статическими
файлами; протокол v2 поверх WebSocket (двоичные сообщения, `wss://`),
который принимает сервер или снимает ретранслятор; звук браузера для
звонка и вызова по радио, потом голос; несколько окон браузера как
несколько сессий пульта одного входа; касания.

**Файлы.** Новые: `arm/web/` (страница, настройки Emscripten),
`dispatch/src/transport_websocket.cpp`, `server/src/websocket.cpp`
(рукопожатие и кадры на стороне сервера), `docs/arm-web.md`. Изменённые:
`arm/CMakeLists.txt`, `audio/` (вывод для веба), `server/src/tcp_server.cpp`.

**Готово, когда:**
- страница на openrts.dev входит на сервер сообщества через ретранслятор
  как ДСП и работает на станции, как настольный АРМ, в Chrome, Firefox и
  Safari (среди них Mac и планшет);
- два окна браузера одного входа, станция и график, идут в ногу;
- WebSocket сервера отказывает кадру не протокола v2, как и его TCP.

### Этап 5: родные светофоры в игре

**Строит.** Маршрут в родном режиме (весь маршрут: `signalling.json5` с
`mode: openrts`), светофоры открываются только централизацией, АБ-3, АБ-4,
АЛСО, перегоны с направлениями, коды АЛС по секциям, пригласительный
(маршрут и команда), автодействие, искусственное размыкание, блокировки и
служебные команды, полная жизнь маршрута без флагов. Сначала одиночная
игра (то же серверное ядро).

**Файлы.** Изменённые: `signalling/src/*` (поведение), `viewer/src/signal_view.cpp`
(огни из `native_view`), `trainplugin/src/dll_world.cpp` (показания RTS
из родного показания), `simulation/src/klub.cpp` (`CabReading`),
`server/src/server_route.cpp` (режим по файлу).

**Готово, когда:**
- на маршруте первой станции в родном режиме: поезд проходит свой путь под
  родными светофорами в одиночной игре, КЛУБ читает коды, DLL локомотивов
  видят показания RTS, и машинист, ведущий правильно, не проезжает
  запрещающих;
- каждый тест правил СНГ этапа 3 выполняется в игре (прогон по сценарию
  через `openrts-signalling --run`);
- тот же маршрут в режиме RTS не изменился (если выключить файл).

### Этап 6: сетевая игра

**Строит.** Районы управления как полномочия (команда вне района
инициатора отвергается с именем распорядителя), роли по командам,
передача (люди, ДНЦ, автоматика; запросы автоматики сбрасываются при
перехвате; автоматика подхватывает маршруты уходящего человека), режимы
станции (диспетчерское, резервное, автономное управление; местные
горловины), согласие соседа на смену направления, журнал и счётчики,
видимые ДНЦ и админам, интерес по районам, хэш при входе; профиль
маршрута, видный на сервере, и настройка сервера «Автоматика маршрутов»
(выкл / только пустые станции / разрешена, по умолчанию — из профиля;
экран 48). Нужны шаги 1–3 протокола v2.

**Файлы.** Изменённые: `server/src/signalling_host.cpp`, `server/src/game_server.cpp`
(входы → инициаторы), `net/v2/signalling.*`, `dispatch/src/*`
(экраны 11, 20–24, 48), `docs/server.md`. Новое: `signalling/include/openrts/signalling/profile.hpp`.

**Готово, когда:**
- боты в роли двух ДСП и ДНЦ на Кубани: команды вне района отвергаются с
  причиной; передача посреди маршрута сохраняет маршрут; автоматика
  подхватывает район отключившегося ДСП по настройке;
- реплицированное по интересу состояние 64 ботов равно серверному; трафик
  на пульт ниже заданного предела (измерено);
- клиент вроде v0.71 получает отказ на хэше с русской причиной.

### Этап 7: задание автором

**Строит.** В Track control, а затем в редакторе: редактор светофоров
(38–40), редактор топологии (41–45), проверка автора (34), правки с
`was`, список сомнений, личная раскладка. Компонент `Signal` редактора
получает родной вид (`editor.md`, этап 5).

**Файлы.** Новые: `editor/src/signal_editor.cpp`, `editor/src/topology_editor.cpp`,
`editor/src/signalling_check.cpp`. Изменённые: `viewer/src/track_control.*`,
`include/openrts/signalling/signalling_file.hpp`.

**Готово, когда:** каждый экран 34, 38–45 есть таким, как нарисован; автор
с нуля делает станцию на Кубани родной (функции, изостык, охранная стрелка
маршрута, правка раскладки), и файл проходит сохранение и загрузку без
потерь; у каждой диагностики из списка есть синтетический случай.

### Этап 8: правила на Luau

**Строит.** `Rules` на Luau: та же `Situation`, только чтение, чистая
функция с бюджетом, одна ВМ на рабочий поток, фиксированная версия API;
проверки маршрутов — только как «вето + причина». Записывается в
`scripting.md`.

**Готово, когда:** таблицы СНГ, переписанные на Luau, дают те же показания
на тестах этапа 3; правило сверх бюджета или бросившее ошибку
останавливается, его светофор показывает `stop` с `rule_failed`, журнал
говорит почему, три ошибки за минуту выключают это правило до
перезагрузки; 1 и 8 потоков сходятся.

### Этап 9: планы, прогноз, автоматика, график (после этапа 6)

**Строит**, в порядке, который даёт исследование Е:
(а) планы поездов на сервере (остановки, пути, времена, порядок,
удержания; правки разницей с журналом; из расписаний, которые ведёт
сервер) и график только для чтения (25, 29) с исполненным графиком,
который пишется сам и выгружается; (б) автоустановка маршрутов модулем
(клиент API) в виде профиля по настройке сервера: СНГ — пустые станции и
поезда, которые ей поручил тот, кто держит станцию; Япония — АВТО / РУЧН
по району и направлению с подсказками в РУЧН; никогда не отменяет
маршрут; маршрут человека для поручённого поезда забирает поезд (15,
30–33, 48); (в) правка графика мышью (26, 27); (г) прогнозные
тревоги с предложениями (28); (д) уведомления машинистам с «принято» (24,
сообщения 41–42); (е) прогноз по блок-участкам. График открывается ДСП так
же, как ДНЦ, на весь участок (открытый вопрос 15). Исполненный график
отмечается сам; отметка вручную — любым ДСП или ДНЦ, только как исключение,
если автоматическая не пришла; у каждой отметки хранится источник,
«автомат» или «вручную» (кто и когда), он виден в карточке поезда (29) и в
журнале.

**Файлы.** Новые: `signalling/src/automation/*.cpp`, `server/src/train_plans.cpp`,
`dispatch/src/train_graph_window.cpp`, `automation_window.cpp`.

**Готово, когда:** игра по сценарию, где автоматика час ведёт станцию по
плану без человека, ни один запрошенный ею маршрут не отвергнут дважды и
каждая линия на графике совпадает с фактическим ходом поездов; правки
графика меняют следующие действия автоматики так, как показал
предпросмотр.

## Тесты и инструменты, сводка

| Тест / инструмент | Этап | Что |
|---|---|---|
| `interlocking_test` | 1 | жизнь маршрута, враждебность, размыкание, отмена, очередь, причины |
| `server_test`, `content.server_kuban` | 1, 2 | режим RTS без изменений |
| `diagram_test` | 1а | раскладки синтетических станций и Краснодара-1 |
| `signalling_derive_test` | 3 | золотые числа, найденные маршруты `.rtsdb`, детерминизм |
| `cis_rules_test` | 3, 5 | последовательности СНГ |
| `signal_engine_test` | 3 | грязные = полный; потоки сходятся |
| `signalling_net_test` | 4, 6 | боты на пультах; репликация равна серверной |
| `server_test` (вход АРМ, линии пути) | 4а | пульт без маршрута; линии равны сети путей сервера |
| `openrts-signalling` | 1а–5 | `--derive --report`, `--layout --png`, `--run <script>` |
| проверки рендера | 2, 5 | светофоры RTS без изменений; родные линзы рисуются |

## Что не решено (выше взяты значения по умолчанию)

1. Время перевода стрелки: **1 с (по умолчанию)**, как сказал
   пользователь; настоящие времена из исследований — 2,5–3 с, спаренной —
   5–6 с — как пресет «реалистично». Движенец (2026-12-14): «Время перевода
   стрелок сделать как в реальности» — правила «Профессиональные» берут
   настоящие времена по типу привода; «Игровые» оставляют 1 с, если
   пользователь не скажет иначе. Времена движенец подтвердил (2026-12-15):
   одиночная стрелка около 3 с, спаренная около 6 с.
2. Участок приближения: по правилам СНГ в родном режиме **(по умолчанию)**;
   «одна секция» остаётся настройкой режима RTS.
3. Ответственные команды: подтверждение, причина, счётчик, журнал
   **(по умолчанию)**; разрешение ДНЦ — настройкой.
4. Ручная очередь ДСП: сохраняется **(по умолчанию)**; «реалистичное
   задание, 40 с» — настройкой. **Решено иначе 19.12.2026** (правила 11):
   маршрут с пульта получает отказ при любых правилах; очередь оставлена
   для собственных маршрутов сервера, автоматики и автодействия.
5. Районы управления и общие горловины: районы — полномочия; автор отдаёт
   горловину одному району; маршрут через другой район — с согласия его
   распорядителя **(по умолчанию)**.
6. Станция без человека: ДНЦ, если он её берёт (ДЦ), иначе пустая — по
   настройке сервера никто (в СНГ по умолчанию «выкл»: поезда ждут у её
   светофоров) или автоматика сервера; передачи явные **(по умолчанию)**.
   ДСП получает станцию только директивой ДНЦ (**решено** движенцем из
   тестеров, 2026-12-15; экран 23).
7. Стиль пульта сначала: АРМ **(по умолчанию)**, релейный пульт вторым.
8. Текст ИСИ: русский как основа, украинские отличия — вариантом
   **(по умолчанию)**.
9. Первая станция: Титаровка для родных светофоров (затем Каневская),
   Краснодар-1 для схемы **(по умолчанию)**.
10. Родной режим поверх маршрута RTS: весь маршрут сразу; наложение одной
    станции на этапе 3 — только предпросмотр **(по умолчанию)**.
11. Пригласительный, **решено** движенцем из тестеров (2026-12-13): как
    в МПЦ — маршрут подготовлен (стрелки заблокированы), директива подана и
    подтверждена ПКМ (правой кнопкой мыши), которую держат до
    проследования светофора головой поезда, после чего светофор
    закрывается за головой, как любой; отпустили раньше — гаснет; таймера,
    продления и упрощённого режима нет (держать до головы недолго). По
    ИСИ — красный и мигающий лунно-белый. Ответственная команда с
    причиной, в журнале, счётчик ответственных обязателен (движенец: «Да,
    ответственная. Счётчик обязательно»). Подтверждено ещё раз 2026-12-15:
    «ДСП отпускает пкм после проследования светофора головой поезда».
12. Пульт ДНЦ: сначала СНГ с графиком, который пишется сам; планы и
    автоустановка маршрутов позже, слоем автоматики **(по умолчанию)**.
13. Режимы: правила сервера «Игровые», вид каждый выбирает сам, новому
    диспетчеру — «Игровой вид» **(по умолчанию)**.
14. Вкладки перегонов у ДСП, **решено** движенцем из тестеров
    (2026-12-14: «Пускай будут. На некоторых мпц есть такое»): схема
    станции показывает по два участка приближения и удаления на путь
    перегона; вкладка со всем перегоном по блок-участкам остаётся
    дополнительной вкладкой, вне главной схемы. Как она выглядит, по фото
    его пульта (13:16): пути — тонкие белые линии; проходной светофор —
    у мачты с номером (чётные на одном пути, нечётные на другом), у
    каждого светофора точка на пути (изостык); под каждым путём ряд из
    четырёх табло «РЦ», «КОД», «КАБ», «ДТ», серые, когда не горят; мосты и
    переходы отмечены поперёк путей с подписью («ПЕРЕХОД»). На его пульте
    проходной — белый кружок; на вкладке он нарисован так же, как
    светофоры станции («Проходные пускай будут как и светофоры на
    станции», тот же движенец): микросветофор со всеми огнями своей
    головы, горящие — своим цветом, и так же входные станций по краям;
    входной соседней станции — без показания, все огни серые
    («Входные соседней без показания (серые или белые)», тот же
    движенец), свой входной — с показанием. Табло (13:38): «РЦ» —
    неисправность рельсовых цепей, «КОД» — неисправность устройств
    кодирования, «КАБ» — повреждение кабеля, «ДТ» — неисправность
    дроссель-трансформатора; рисуем только «РЦ» и «КОД» («Каб … (не надо
    нам)», «Дт … (не надо нам)»), каждое горит красным при неисправности
    на своём пути («Рц и код красные», тот же движенец). Лист 49.

![49](../images/signalling/49-dsp-stretch-tab.png)
15. ГИД у ДСП, **решено** движенцем из тестеров (2026-12-13): те же
    возможности, что у ДНЦ («так же, как и для ДНЦ»); весь участок; график
    отмечается сам, а вручную отмечает любой, ДСП или ДНЦ, только в
    исключительных случаях («если не нарисовалось автоматически»); в
    карточке поезда у каждой отметки — источник, «автомат» / «вручную».
    Две ручные правки одной отметки: остаётся последняя, обе в журнале
    **(по умолчанию)**.
16. Автоматика в профиле СНГ, **решено** разработчиком
    (2026-12-14): настройка сервера, по умолчанию «выкл»; «разрешена» в
    СНГ — поезда, которые поручил и забирает обратно тот, кто держит
    станцию, без АВТО/РУЧН по направлениям и без подсказок
    (подтверждено).
    Япония и другие страны — свои профили, строятся вместе со своими
    маршрутами.
