# Своя сигнализация: план реализации

> Перевод [`docs/native-signalling-implementation.md`](../native-signalling-implementation.md).
> Основной текст — английский: при расхождении верен он.

Статус: план (2026-12-13), не начат. Он превращает `native-signalling.md`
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
  занята или свободна целиком. Виды: путевая, стрелочная, блок-участок,
  глухое пересечение.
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

enum class SectionKind : std::uint8_t { track, switch_area, block, diamond };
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

`include/openrts/net/v2/signalling.hpp`, типы сообщений протокола v2 32–47:

| Тип | Сообщение | Направление | Что |
|---|---|---|---|
| 32 | `sig_world` | s→c | режим, хэш инфраструктуры, отпечаток файла сигнализации, вариант правил |
| 33 | `sig_snapshot` | s→c | всё состояние районов, которые интересны клиенту |
| 34 | `sig_changes` | s→c | отсортированный список изменений тика, отфильтрованный по интересу |
| 35 | `sig_command` | c→s | `Command` (инициатора заполняет сервер по входу) |
| 36 | `sig_reply` | s→c | `Reply` с причинами и токеном подтверждения |
| 37 | `sig_preview_ask` | c→s | `SetRoute` для предпросмотра |
| 38 | `sig_preview` | s→c | кандидаты и что им мешает |
| 39 | `sig_journal` | s→c | записи журнала (команды, ответственные, отказы, тревоги) |
| 40 | `sig_interest` | c→s | районы, станции или «рядом с моим поездом» |
| 41 | `driver_notice` | s→c | приказ или уведомление машинисту (позже) |
| 42 | `driver_ack` | c→s | «принято» (позже) |
| 43 | `sig_digest` | s→c | каждые 5 с: эпоха, seq и хэш состояния по каждому интересующему району |
| 44 | `sig_resync` | c→s | «пришли мне снимок»: эпоха и последний seq, который применил клиент |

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
    игра): «Игровые» (стрелка 1 с, ручная очередь, ответственная команда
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

### Очередь маршрутов

![13](../images/signalling/13-queue-panel.png)
13. **Очередь** (13): карточки во всех состояниях (задаётся, ждёт и
    почему, задан, отменяется, отказ, удержан), кто просил (ДСП, ДНЦ,
    автоматика, план), приоритет, удержание, отмена; фильтры. Очередь —
    добавка openRTS: на МПЦ движенца её нет («У меня накопления нет»,
    2026-12-14); она идёт с правилами «Игровые» (открытый вопрос 13).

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
    станция переходит, только когда ДСП нажмёт у себя «Принять». Если ДНЦ
    на сервере нет, запрос удовлетворяет сам сервер, с записью в журнал
    **(по умолчанию)**. При «только пустые станции» автоматика со станции
    уходит.

![24](../images/signalling/24-dnc-order.png)
24. **Приказ машинисту** (24): шаблон, текст, отправлен, доставлен, принят.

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
      он сверил по листу 25 (2026-12-15); на станции — горизонтальная
      полоса по пути (на фото жёлто-белая);
    - метки путей у окон и треугольнички у станций с фото не рисуем:
      движенец — «Метки и треугольники нам с тобой не нужны».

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
столбиков (с направлением замыкания), глухие пересечения как одна секция
обоих путей, стрелки со временем перевода, машина состояний маршрута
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
  три новые: промежуточная станция, узловая станция с глухим пересечением,
  двусторонний перегон): отказанное задание ничего не меняет; каждый вид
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
   задание, 40 с» — настройкой.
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
