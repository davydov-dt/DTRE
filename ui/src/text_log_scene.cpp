// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The game's log in Russian: the scene, the activity, the renderer (viewer/src/viewer_scene.cpp, activity_view.cpp, cargo_view.cpp, signal_view.cpp, thunder_view.cpp, road_traffic.cpp, particle_effects.cpp, train_extra_sounds.cpp, renderer/src). The key is the English text as the
// code writes it (tr, trf), printf conversions kept in their order.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // viewer/src/missing_models.cpp
    {"models check: the list was not written: %s", "проверка моделей: список не записан: %s"},
    {"Route %s: objects whose model is found nowhere: %zu (models: %zu).", "Маршрут %s: объектов без модели: %zu (моделей: %zu)."},
    {"Neither RTS nor openRTS draws such an object. Copy its model (.s and .sd) into the route's SHAPES folder and the "
     "model's textures into its TEXTURES folder.",
     "Такие объекты не рисуют ни RTS, ни openRTS. Скопируйте модель (.s и .sd) в папку SHAPES маршрута, а её текстуры — в папку TEXTURES."},
    {"%s: objects: %zu", "%s: объектов: %zu"},
    {"  found in no installed route", "  нет ни в одном установленном маршруте"},
    {"  found in: %s", "  есть в: %s"},
    {"%s (in %s)", "%s (есть в %s)"},
    {"%s (nowhere)", "%s (нигде нет)"},
    {"  textures the route lacks: %s", "  текстур нет в маршруте: %s"},
    {"  tile %d %d, UiD %u, x %.1f y %.1f z %.1f", "  тайл %d %d, UiD %u, x %.1f y %.1f z %.1f"},
    {"  ... and %zu more", "  … и ещё %zu"},
    {"route %s: objects without a model: %zu (models: %zu); the list: %s", "маршрут %s: объектов без модели: %zu (моделей: %zu); список: %s"},
    {"models check: %s", "проверка моделей: %s"},
    {"models check: an exception of an unknown type", "проверка моделей: исключение неизвестного типа"},
    // viewer/src/viewer_scene.cpp
    {", %zu do not fit (%s)", ", не подошли: %zu (%s)"},
    {"snapshot: %zu junctions set", "снимок: переведено стрелок: %zu"},
    {"snapshot: %zu signal heads set", "снимок: выставлено головок светофоров: %zu"},
    {"snapshot: train %u: %s", "снимок: поезд %u: %s"},
    {"snapshot: %zu of %zu trains to put on the track", "снимок: поездов к постановке на путь: %zu из %zu"},
    {"shape: %s ready", "модель: %s готова"},
    {"shape: loading %s and its textures", "модель: загрузка %s с её текстурами"},
    {"forest clearance: %zu pieces of track and road, %lld ms", "просеки в лесу: участков путей и дорог %zu, %lld мс"},
    {"environment: the route has none of its own, openRTS's sun and sky are used",
     "окружение: у маршрута нет своего, взяты солнце и небо openRTS"},
    {"train: %s", "поезд: %s"},
    {"train: no path '%s' on the route", "поезд: на маршруте нет пути '%s'"},
    {"route streaming: 3x3 tiles, async world/shape/ACE jobs", "подгрузка маршрута: 3x3 тайла, мир, модели и ACE грузятся в фоне"},
    {"flycam: RMB look, WASD move, Q/E vertical, Shift boost, F toggle",
     "свободная камера: ПКМ — обзор, WASD — движение, Q/E — вверх и вниз, Shift — быстрее, F — включить или выключить"},
    {"saved game: %s: %s", "сохранение: %s: %s"},
    {"saved game: %s", "сохранение: записано %s"},
    {"saved game: the open stores: %s", "сохранение: открытые склады: %s"},
    {"an open store's model %s: %s", "модель открытого склада %s: %s"},
    {"saved game: %s put back (%zu junctions thrown)", "сохранение: %s загружено (переведено стрелок: %zu)"},
    {"loading: %d s, train settled %s, %zu of its shapes; tiles %zu, models %zu, uploads %zu, terrain %zu",
     "загрузка: %d с, поезд на месте: %s, его моделей ещё %zu; тайлов %zu, моделей %zu, загрузок на видеокарту %zu, земли %zu"},
    {"loading: done in %.1f s", "загрузка: готово за %.1f с"},
    {"ray shadows: opacity micromaps on", "тени лучами: микрокарты прозрачности включены"},
    {"ray shadows: opacity micromaps off", "тени лучами: микрокарты прозрачности выключены"},
    {"rays: no room for more geometries' entries (%u in use); the rest opaque, their surfaces not known",
     "лучи: нет места для записей новых геометрий (занято %u); остальные непрозрачны, их поверхности не известны"},
    {"rays: no room for more surfaces' normals (%u in use); the rest without theirs",
     "лучи: нет места для новых нормалей поверхностей (занято %u); остальные — без них"},
    {"rays: tables in use: entries %u of %u, cut-outs' UVs %u of %u, normals %u of %u, materials %u of %u",
     "лучи: занято в таблицах: записей %u из %u, UV вырезов %u из %u, нормалей %u из %u, материалов %u из %u"},
    {"rays: no room for more surfaces' materials (%u in use); the rest without theirs",
     "лучи: нет места для новых материалов поверхностей (занято %u); остальные — без них"},
    {"loading: given up after %g s, %zu still loading (train settled %s, %zu of its shapes; tiles %zu, models %zu, uploads %zu, terrain %zu)",
     "загрузка: ожидание прервано через %g с, ещё грузится %zu (поезд на месте: %s, его моделей ещё %zu; тайлов %zu, моделей %zu, "
     "загрузок на видеокарту %zu, земли %zu)"},
    {"loading: the world around the camera is behind (%zu to load for %d s); the loaders take the loading's threads till it is in",
     "загрузка: мир вокруг камеры отстаёт (ещё грузится %zu уже %d с); загрузчики берут потоки загрузки, пока не догрузится"},
    {"loading: the world around the camera is in; the loaders keep to the game's threads again",
     "загрузка: мир вокруг камеры догружен; загрузчики снова в потоках игры"},
    {"lightning: a test strike %d m ahead", "молния: пробный удар в %d м впереди"},
    {"speed post digits %s: %s", "цифры знаков скорости %s: %s"},
    {"activity: reported %s: %s", "сценарий: доклад %s: %s"},
    {"environment '%s' not loaded: %s", "окружение '%s' не загружено: %s"},
    {"world: %zu models of tiles left behind let go (%zu in all; the route keeps %zu, the library %zu)",
     "мир: отпущено моделей оставшихся позади тайлов: %zu (всего %zu; маршрут держит %zu, библиотека %zu)"},
    {"cab screen texture %s: %s", "текстура экрана кабины %s: %s"},
    {"track retarders: %s", "вагонные замедлители: %s"},
    {"track retarders: %zu, their points %zu (not on the track %zu)", "вагонных замедлителей: %zu, их точек %zu (не на пути %zu)"},
    {"track network not loaded: %s", "путевая сеть не загружена: %s"},

    // viewer/src/activity_view.cpp
    {"activity: event %u/%u at %s", "сценарий: событие %u/%u в %s"},
    {"activity: menu %d (MainActivityMenu)", "сценарий: меню %d (MainActivityMenu)"},
    {"activity: menu %d", "сценарий: меню %d"},
    {"activity: started at %s, the player's train %u %u, %zu events", "сценарий: начат в %s, поезд игрока %u %u, событий %zu"},
    {"activity: put back at %s, %zu scripts waiting, %zu services in play",
     "сценарий: восстановлен на %s, ожидающих скриптов %zu, сервисов в игре %zu"},
    {"activity: traffic train %u %u started at %s", "сценарий: поезд трафика %u %u запущен в %s"},
    {"activity: train %u %u uncoupled: %zu + %zu cars", "сценарий: поезд %u %u расцеплен, вагонов: %zu + %zu"},
    {"activity: WagonState %s not known here", "сценарий: WagonState %s openRTS пока не знает"},
    {"activity: condition %s not run yet", "сценарий: условие %s openRTS пока не выполняет"},
    {"activity: signal at %d %d %g %g held", "сценарий: светофор в %d %d %g %g удерживается"},
    {"activity: signal at %d %d %g %g let go", "сценарий: светофор в %d %d %g %g отпущен"},
    {"activity: SignalOverride: no signal at %d %d %g %g", "сценарий: SignalOverride: нет светофора в %d %d %g %g"},
    {"activity: train %u %u is now service %u's train %u", "сценарий: поезд %u %u теперь в сервисе %u, поезд %u"},
    {"activity: block point %u %d enabled", "сценарий: точка блокировки %u %d включена"},
    {"activity: block point %u %d released", "сценарий: точка блокировки %u %d освобождена"},
    {"activity: cuts from train %u %u become %u %u", "сценарий: отцепы от поезда %u %u станут поездом %u %u"},
    {"activity: cuts from train %u %u become unnamed", "сценарий: отцепы от поезда %u %u станут безымянными"},
    {"activity: spawn train %u %u at %s", "сценарий: появление поезда %u %u в %s"},
    {"activity: service %u starts %s", "сценарий: сервис %u, запуск: %s"},
    {"activity: ModifyWagons %s not run yet", "сценарий: ModifyWagons %s openRTS пока не выполняет"},
    {"activity: completed at %s", "сценарий: выполнен в %s"},
    {"activity: failed at %s", "сценарий: провален в %s, пройти не удалось"},
    {"activity: outcome %s not run yet", "сценарий: действие %s openRTS пока не выполняет"},

    // viewer/src/cargo_view.cpp
    {"cargo: %zu kinds (%zu openRTS's), %zu wagon types, %zu cargo objects",
     "груз: видов %zu (своих openRTS %zu), типов вагонов %zu, грузовых объектов %zu"},
    {"cargo model '%s': %s", "модель груза '%s': %s"},
    {"cargo: Num3 on pickup %u: %s", "груз: Num3 у пункта погрузки %u: %s"},
    {"cargo: %s: no poured cargo is called %s, left out of what is unloaded here", "груз: %s: насыпного груза %s нет, в списке выгружаемых он пропущен"},

    // viewer/src/signal_view.cpp
    {"signals: %s", "светофоры: %s"},
    {"signals: %zu objects, %zu heads, %zu scripts", "светофоры: объектов %zu, головок %zu, скриптов %zu"},
    {"train passed a signal at %s", "поезд проехал светофор с показанием %s"},
    {"signal light %s %u (%s): %ld mm behind its lens's glass, drawn in front of it",
     "огонь светофора %s %u (%s): на %ld мм за стеклом линзы, рисуется перед ним"},

    // viewer/src/thunder_view.cpp
    {"thunder: %s: %s", "гром: %s: %s"},
    {"thunder: %zu near, %zu middle, %zu far claps", "гром: раскатов вблизи %zu, на среднем расстоянии %zu, вдали %zu"},
    {" (no SOUND/OPENRTS/THUNDER: the openrts-thunder pack is missing)", " (нет SOUND/OPENRTS/THUNDER: не хватает пакета openrts-thunder)"},

    // viewer/src/road_traffic.cpp, particle_effects.cpp
    {"road traffic: %s", "движение на дорогах: %s"},
    {"people: %s: %s", "люди: %s: %s"},
    {"players' figures: %zu, %zu drawn", "фигуры игроков: %zu, видно %zu"},
    {"platform people: %zu platforms, %zu worked out, %zu people, %zu drawn", "люди на платформах: платформ %zu, разобрано %zu, людей %zu, видно %zu"},
    {"car shape '%s': %s", "модель автомобиля '%s': %s"},
    {"effect texture %s: %s", "текстура эффекта %s: %s"},

    // viewer/src/train_extra_sounds.cpp
    {"brake squeal: %s", "скрип тормозов: %s"},
    {"none (no recorded squeal in the content: silent)", "нет (в контенте нет записи скрипа: без звука)"},
    {", the stop's moan", ", стон при остановке"},
    {", no stop's moan (no SOUND/OPENRTS/BRAKES/stop_moan.wav)", ", без стона при остановке (нет SOUND/OPENRTS/BRAKES/stop_moan.wav)"},
    {", the stop's squeak", ", писк при остановке"},

    // renderer/src/model_renderer.cpp
    {"texture '%s': %s: %s; decoded", "текстура '%s': %s: %s; взята распакованной"},
    {"texture '%s': smoothed BC7 in %d ms", "текстура '%s': сглаженная BC7 за %d мс"},
    {"model '%s': not made: %s", "модель '%s': не создана: %s"},
    {"model '%s': textures not encoded ahead: %s", "модель '%s': текстуры не сжаты заранее: %s"},
    {"fonts: the interface's font is %s", "шрифты: шрифт интерфейса — %s"},
    {"fonts: no system font with Cyrillic found (Consolas, Segoe UI, Arial...); Russian letters show as question marks",
     "шрифты: системный шрифт с кириллицей не найден (Consolas, Segoe UI, Arial...); русские буквы будут знаками вопроса"},
    {"model '%s': not made (no geometry, or the video memory is full)", "модель '%s': не создана (нет геометрии или кончилась видеопамять)"},
    {"texture '%s': as BC7: %s; as BC1", "текстура '%s': в BC7: %s; взята BC1"},
    {"texture '%s': as BC1: %s; as RGBA8", "текстура '%s': в BC1: %s; взята RGBA8"},
    {"texture '%s': %ux%u %s in %d ms", "текстура '%s': %ux%u %s за %d мс"},
    {"texture '%s': compressed: %s; as RGBA8", "текстура '%s': сжатая: %s; взята RGBA8"},
    {"texture '%s': upload failed (%s)", "текстура '%s': не удалось загрузить на видеокарту (%s)"},
    {"texture '%s': not enough video memory, left out", "текстура '%s': не хватило видеопамяти, пропущена"},
    {"texture '%s': not enough video memory, trying %u texels a side", "текстура '%s': не хватило видеопамяти, пробуем %u текселей по стороне"},
    {"the frame's commands are invalid (see the WebGPU error above): the frame is left out",
     "команды кадра недействительны (см. ошибку WebGPU выше): кадр пропущен"},
    {"video memory short (%s): the textures at most %u texels a side in this run",
     "не хватает видеопамяти (%s): текстуры в этом запуске не больше %u текселей по стороне"},
    {"video memory short: %u of %u MB used, the models' textures only %u MB of it: their size left as it is "
     "(less anti-aliasing, a lower shadows' quality or no ray shadows free more)",
     "не хватает видеопамяти: занято %u из %u МБ, а текстуры моделей из них всего %u МБ: их размер не снижаем "
     "(больше освободят меньшее сглаживание, качество теней пониже или выключенные тени лучами)"},
    {"a texture or buffer not made", "не создалась текстура или буфер"},
    {"its budget nearly used", "её бюджет почти исчерпан"},
    // 2026-12-21: a small card steps earlier, the player told; the floods
    // of lines counted (renderer/src/video_memory.cpp, window_viewer.cpp).
    {"more in use than its budget", "занято больше её бюджета"},
    {"it fills fast while loading", "она быстро заполняется при загрузке"},
    {"Not enough video memory: the textures are made smaller (at most %u points a side) so the game goes on "
     "without errors. Lower graphics settings or compressed textures keep them sharp.",
     "Не хватает видеопамяти: текстуры уменьшены (не больше %u точек по стороне), чтобы игра шла без ошибок. "
     "Сохранить их чёткими помогут настройки графики пониже или сжатие текстур."},
    {"video memory short: %llu out-of-memory errors so far", "не хватает видеопамяти: ошибок нехватки памяти уже %llu"},
    {"video memory short: %llu models not made so far", "не хватает видеопамяти: не создано моделей уже %llu"},
    {"video memory short: %llu textures not loaded so far", "не хватает видеопамяти: не загружено текстур уже %llu"},
    {"video memory short: %llu models kept at their old version so far", "не хватает видеопамяти: моделей оставлено в прежней версии уже %llu"},
    {"texture '%s': %s", "текстура '%s': %s"},

    // renderer/src/model_library.cpp
    {"%s: %s (previous kept)", "%s: %s (оставлена прежняя версия)"},
    {"%s: GPU model creation failed (previous kept)", "%s: не удалось создать модель на видеокарте (оставлена прежняя версия)"},
    {"hot reload: %s", "горячая перезагрузка: %s"},
    {"hot reload: %zu model(s), %zu texture(s)", "горячая перезагрузка: моделей %zu, текстур %zu"},
    {"textures: %s, season %d, weather %d: %zu model(s) to reload", "текстуры: %s, сезон %d, погода %d: моделей к перезагрузке %zu"},
    {"the experimental path chosen: %zu model(s) to reload with its maps and ray data",
     "выбран новый рендер: моделей к перезагрузке %zu (его карты материалов и данные лучей)"},
    {"loading threads: %zu logical processors; OPENRTS_LOAD_THREADS=legacy: each loader by its old limits",
     "потоки подгрузки: логических процессоров %zu; OPENRTS_LOAD_THREADS=legacy: у каждого загрузчика прежние пределы"},
    {"loading threads: %zu logical processors; %zu jobs at once while loading, %zu in the game (below normal priority)",
     "потоки подгрузки: логических процессоров %zu; задач сразу: %zu при загрузке, %zu в игре (с пониженным приоритетом)"},
    {"loading threads: %zu logical processors; %zu jobs at once while loading, %zu in the game (normal priority: "
     "too few processors to lower it)",
     "потоки подгрузки: логических процессоров %zu; задач сразу: %zu при загрузке, %zu в игре (обычный приоритет: "
     "процессоров слишком мало, чтобы его снижать)"},
    {"the inspector or the editor opened: %zu model(s) to reload with the meshes to choose by",
     "открыт инспектор или редактор: моделей к перезагрузке %zu (сетки для выбора)"},
    {"textures: largest side %u (0: as the files): %zu model(s) to reload",
     "текстуры: наибольшая сторона %u (0: как в файлах): моделей к перезагрузке %zu"},

    // renderer/src/sky_renderer.cpp, terrain_renderer.cpp
    {"sky texture '%s': not found", "текстура неба '%s' не найдена"},
    {"sky texture '%s': %s", "текстура неба '%s': %s"},
    {"terrain texture '%s': %s", "текстура земли '%s': %s"},
    {"upload failed", "не удалось загрузить на видеокарту"},

    // renderer/src/model_materials.cpp
    {"material: %s", "материал: %s"},
    {"%s: cannot be read", "%s: не читается"},
    {"%s (its last good reading kept)", "%s (оставлено последнее удачное прочтение)"},
    {"%s: the tangents could not be made; its normal maps are left off", "%s: касательные построить нельзя; карты нормалей пропущены"},
    {"%s: %zu triangles with a normal map but no texture area: the map is left off on them",
     "%s: треугольников с картой нормалей, но без площади в текстуре: %zu; на них карта пропущена"},
};

} // namespace

std::span<const TextPair> log_scene_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
