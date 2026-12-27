# Документация openRTS на русском

> Это техническая документация: как устроен openRTS. Если вы хотите
> играть, начните с раздела [Игрокам](players/index.md); крупные системы
> игры коротко описаны в разделе [Простыми словами](plain/index.md), API
> модов — в [API скриптинга](api/index.md).

Здесь лежат русские копии документов из `docs/` с той же структурой папок:
`docs/ru/X.md` — перевод `docs/X.md`, `docs/ru/reverse/X.md` — перевод
`docs/reverse/X.md`.

**Основной текст — английский.** При расхождении верен он. Исключение —
разделы для игроков (`players/`, `plain/`): они пишутся сначала
по-русски, английские копии лежат в `docs/players/` и `docs/plain/`. Изменение
английского документа вносится и в его русскую копию в той же правке.
Адреса, имена функций, полей и ключевых слов, пути и команды оставлены как
есть; метки уверенности CONFIRMED / PROBABLE / UNKNOWN тоже.

## Подсистемы

| Документ | О чём |
|---|---|
| [roadmap.md](roadmap.md) | план и текущее состояние |
| [car-architecture.md](car-architecture.md) | архитектура вагона и состава (проект): вагоны как сущности, компоненты, модули, стандартные классы |
| [editor.md](editor.md) | редактор карт (план): вкладки Edit и Play, проект и сборка маршрута, конвертер RTS → openRTS, земля, путь, объекты на путях, MCP |
| [scene.md](scene.md) | сцены редакторов (дизайн): объекты и компоненты, файлы JSON5 |
| [assets.md](assets.md) | ассеты редакторов (дизайн): типы, импорт, кэш, горячая перезагрузка |
| [train.md](train.md) | поезд: физика, тормоза, клавиатурный машинист, сцепка, кабина |
| [control-desk.md](control-desk.md) | пульты и джойстики игрока: назначение на органы кабины, как кабина повторяет пульт, устройства, файл |
| [controls-api.md](controls-api.md) | кабина для своих программ на том же компьютере: приборы, лампы, управление органами, протокол |
| [train-systems.md](train-systems.md) | огни, пантографы, песок, двери без DLL; табло и свет кабины; кабели и ремонт сцепки; АЛСН; смена кабины; нативные плагины; ток и пережог провода |
| [train-dll.md](train-dll.md) | что такое DLL локомотива; мост к старым DLL и API нативных плагинов |
| [dll-vs-real.md](dll-vs-real.md) | где DLL локомотивов расходятся с настоящим подвижным составом (оставлено как есть до своих систем) и что сказать игроку |
| [track.md](track.md) | путевая сеть: геометрия, топология, стрелки |
| [signals.md](signals.md) | сигналы и их скрипты |
| [paths.md](paths.md) | маршруты поездов, бронирование стрелок, трек-контроль |
| [activities.md](activities.md) | сценарии RTS (`RTS_ACT`): что читается, старт, события |
| [traffic.md](traffic.md) | поезда трафика (ИИ) как в RTS, блок-точки |
| [sound.md](sound.md) | звук: скрипты `.sms`, звуки мира, поездов и кабины |
| [electrification.md](electrification.md) | электрификация: секции, подстанции, напряжение |
| [net.md](net.md) | сетевая игра на сервере RTS: протокол, снимок мира, свои и чужие поезда, сцепка, звук, электроснабжение, `openrts-net-dump` |
| [server.md](server.md) | сервер openRTS (Legacy): запуск, команды диспетчера, что он решает и пересылает |
| [world-objects.md](world-objects.md) | леса, переезды, автомобили, вода, осадки и дым |
| [cargo.md](cargo.md) | грузы и погрузка: пункты погрузки, Num3, окно крана, свои грузы openRTS |
| [weather.md](weather.md) | погода и гроза: молнии, их свет на облаках и сцене, канал, сеть |
| [experimental-effects.md](experimental-effects.md) | новый рендер: что делает и сколько стоит |
| [pbr-materials.md](pbr-materials.md) | материалы openRTS (PBR): файлы JSON5, карты, выгрузка модели в glTF, инспектор |
| [profiling.md](profiling.md) | профилирование с Tracy: сборка, что размечено, как добавить зону |
| [shaders.md](shaders.md) | шейдеры рендерера: файлы `renderer/shaders`, как попадают в программу, правка без сборки |
| [vfs.md](vfs.md) | виртуальная файловая система, паки и моды |
| [inspector.md](inspector.md) | инспектор (F12): объекты карты, свойства, переопределения моделей |
| [tape.md](tape.md) | лента как в RTS: клавиши, файл, поля строки, что читает `lenta.xls`; окно ленты скоростемера |
| [scripting.md](scripting.md) | скрипты на Luau: песочница, свой ВР (`ORTSBrakeDistributor`), стенд ВР |

Пошаговое руководство по пакам и модам изначально написано по-русски:
[`docs/vfs-tutorial-ru.md`](../vfs-tutorial-ru.md).

## Разбор RTS (reverse)

| Документ | О чём |
|---|---|
| [runtime-overview.md](reverse/runtime-overview.md) | обзор работы `rts1.exe`: главный цикл, физика поезда, решатель сцепок, сход |
| [train-dll.md](reverse/train-dll.md) | слой RTS ↔ DLL локомотива: вызовы, ведущие и ведомые, кабина, огни, ток в линии, АЛСН |
| [legacy-dll-abi.md](reverse/legacy-dll-abi.md) | ABI старых DLL: загрузка, `InitRTSLibrary`, `DLLVersion`, адаптеры |
| [rolling-stock.md](reverse/rolling-stock.md) | как RTS читает составы, локомотивы и вагоны |
| [brakes.md](reverse/brakes.md) | тормоза в RTS |
| [air-brakes-real.md](reverse/air-brakes-real.md) | настоящие пневматические тормоза 1520 мм (не RTS) |
| [car-menu.md](reverse/car-menu.md) | меню вагона (Num3) |
| [cargo.md](reverse/cargo.md) | грузы, пункты погрузки и погрузка: форматы, что есть на маршрутах, план |
| [cab-screens.md](reverse/cab-screens.md) | экраны кабины (дисплеи SCREEN) и другие дисплеи |
| [signals.md](reverse/signals.md) | `sigcfg.dat`, `sigscr.dat` и машина сигналов |
| [track.md](reverse/track.md) | путевая сеть в RTS |
| [shape-animation.md](reverse/shape-animation.md) | анимации моделей |
| [shape-rendering.md](reverse/shape-rendering.md) | отрисовка моделей, проходы, освещение |
| [sky.md](reverse/sky.md) | небо и время суток |
| [terrain.md](reverse/terrain.md) | рельеф и выбор окружения |
| [dispatcher.md](reverse/dispatcher.md) | пульт диспетчера, трек-контроль, модуль маршрутов |
| [traffic.md](reverse/traffic.md) | поезда трафика (ИИ): поля сценария, постановка, регулятор, блок-точки |
| [multiplayer.md](reverse/multiplayer.md) | сетевая игра: клиент, мини-сервер, сервер диспетчера |
| [multiplayer-protocol.md](reverse/multiplayer-protocol.md) | каталог сетевых пакетов: содержимое, направления, обработка |
