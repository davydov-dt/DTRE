// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The game's log in Russian: the window, the start, the graphics (viewer/src/window_viewer.cpp, main.cpp, dlss_upscaler.cpp, vr_session.cpp, graphics_presets_ui.cpp, viewer_state.cpp). The key is the English text as the
// code writes it (tr, trf), printf conversions kept in their order.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // The window and the graphics (window_viewer.cpp).
    {"the window: its images are made anew (%s)", "окно: изображение настроено заново (%s)"},
    {"they were late", "опаздывало"},
    {"the window's mode", "сменился режим окна"},
    {"the window is back", "окно развёрнуто"},
    {"HDR output: the surface offers no RGBA16Float, SDR output", "вывод HDR: окно не принимает формат RGBA16Float, вывод в SDR"},
    {"texture cache: removed %llu files, %llu MB", "кэш текстур: удалено файлов — %llu, освобождено %llu МБ"},
    {"debug view saved: %s", "отладочный вид сохранён: %s"},
    {"GPU: %s (%s, %s)", "видеокарта: %s (%s, %s)"},
    {"WebGPU device failed: %s", "Не удалось создать устройство WebGPU: %s"},
    {"Graphics API asked: %s (%s)", "Запрошенный графический API: %s (%s)"},
    {"--backend", "ключ --backend"},
    {"chosen in the settings", "выбран в настройках"},
    {"the automatic choice", "автоматический выбор"},
    {"GLFW initialization failed.", "Не удалось инициализировать GLFW."},
    {"HDR frame: Rgba16Float, tone curve (AgX in the experimental path)", "кадр HDR: Rgba16Float, тональная кривая (AgX в новом рендере)"},
    {"antialiasing: %ux MSAA, alpha-to-coverage", "сглаживание: MSAA %ux, alpha-to-coverage"},
    {"antialiasing: off", "сглаживание: выключено"},
    {" (%ux asked: not offered by this device)", " (запрошено %ux: эта видеокарта так не умеет)"},
    {", anisotropy %ux", ", анизотропная фильтрация %ux"},
    {"HDR output: DirectX 12 or Vulkan only (the graphics API in the launcher), SDR output",
     "вывод HDR: только на DirectX 12 или Vulkan (графический API — в меню запуска), вывод в SDR"},
    {"HDR output: scRGB, paper white %g nits, peak %g nits", "вывод HDR: scRGB, белый %g нит, пик %g нит"},
    {"VR off: %s", "VR выключен: %s"},
    {"VR off: this build has no OpenXR (openRTS's wgpu-native, docs/vr.md)",
     "VR выключен: в этой сборке нет OpenXR (нужен wgpu-native openRTS, docs/vr.md)"},
    {"ImGui initialization failed.", "Не удалось инициализировать ImGui."},
    {"graphics: the models' shaders ready in %.2f s", "графика: шейдеры моделей готовы за %.2f с"},
    {"graphics: %s works (%s)", "графика: %s работает (%s)"},
    {"graphics: the light kept in the world is off: %u storage buffers a stage, 10 wanted",
     "графика: свет, хранимый в мире, выключен: буферов хранения на стадию %u, нужно 10"},
    {"graphics: adapter %s, %s, driver %s", "графика: адаптер %s, %s, драйвер %s"},
    {"graphics: video cards (%s): %s", "графика: видеокарты (%s): %s"},
    {"discrete card", "дискретная"},
    {"integrated card", "встроенная"},
    {"software (CPU)", "программная (CPU)"},
    {"graphics: %s has only a software adapter (no video card's driver for it); the next API tried",
     "графика: у %s только программный адаптер (нет драйвера видеокарты для него); пробуется следующий API"},
    {"graphics: Intel's integrated graphics: DirectX 12 tried before Vulkan (several times faster on them)",
     "графика: встроенная графика Intel: DirectX 12 пробуется раньше Vulkan (на ней он в разы быстрее)"},
    {"graphics: drawn in software, by the CPU: no API has this video card (its Vulkan, Direct3D 12 and OpenGL drivers missing or too old); expect about a frame a second",
     "графика: рисует процессор, программно: ни один API не видит видеокарту (драйверов Vulkan, Direct3D 12 и OpenGL нет или они слишком старые); будет около кадра в секунду"},
    {"graphics: no video card's name holds OPENRTS_GPU=%s; the fastest taken",
     "графика: ни в одном имени видеокарты нет OPENRTS_GPU=%s; взята самая быстрая"},
    {"graphics: on the device: %s", "графика: включено на устройстве: %s"},
    {"graphics: offered, not taken: %s", "графика: есть у адаптера, не включено: %s"},
    {"graphics: not there (* none in the C API): %s", "графика: нет (* нет в C API wgpu-native): %s"},
    {"graphics: limits, the adapter's/the device's: %s", "графика: лимиты, у адаптера/у устройства: %s"},
    {"Model renderer initialization failed.", "Не удалось инициализировать отрисовку моделей."},
    {"The sky's light could not be made: the physically based light keeps the old sky light.",
     "Свет неба создать нельзя: физическое освещение остаётся со старым светом неба."},
    {"graphics: the effects' shaders ready, %.2f s from the start of the graphics", "графика: шейдеры эффектов готовы, %.2f с от начала запуска графики"},
    {"Scene effects initialization failed.", "Не удалось инициализировать эффекты сцены."},
    {"sound: %s, running silent", "звук: %s, игра идёт без звука"},
    {"sound: %s, the device at %u Hz, mixed at %u Hz, %u channels, %u periods of %.1f ms",
     "звук: %s, устройство на %u Гц, смешивается на %u Гц, каналов %u, периодов %u по %.1f мс"},
    {"sound: the output does not keep up: %.1f s of sound in %.1f s; mixing takes %.1f ms (at most %.1f) for %.1f ms, voices heard %zu",
     "звук: вывод не успевает: %.1f с звука за %.1f с; смешивание занимает %.1f мс (самое долгое %.1f) на %.1f мс, слышно голосов: %zu"},
    {"OpenGL: the map editor draws without MSAA", "OpenGL: редактор карт рисует без сглаживания MSAA"},
    {"OpenGL: the experimental renderer and the depth copy for ReShade are not available "
     "(wgpu cannot read depth textures with textureLoad in GLSL); the RTS path only.",
     "OpenGL: новый рендер и копию глубины для ReShade включить нельзя "
     "(wgpu в GLSL не читает текстуры глубины через textureLoad); работает только рендер RTS."},
    {"openRTS: the graphics device was lost (%s); the game ends. Another graphics API may hold it.",
     "openRTS: устройство видеокарты потеряно (%s); игра завершается. Другой графический API может его удержать."},
    {"DLSS: available", "DLSS: доступен"},
    {"Windowed viewer requires GLFW on Windows.", "Для окна игры в Windows нужен GLFW."},
    // Graphics presets, the settings (graphics_presets_ui.cpp, viewer_state.cpp).
    {"graphics preset applied: %s", "графика: применён пресет «%s»"},
    {"graphics preset from the clipboard: %s", "графика: пресет «%s» из буфера обмена"},
    {"settings: copied from %s to %s", "настройки: скопированы из %s в %s"},
    // VR and DLSS (vr_session.cpp, dlss_upscaler.cpp).
    {"VR: %s failed (%d)", "VR: сбой %s (%d)"},
    {"VR: %s, %u eyes of %u x %u", "VR: %s, глаз: %u, каждый %u x %u"},
    {"DLSS: no presenting swapchain (Streamline's bookkeeping may grow)",
     "DLSS: нет swapchain для показа кадров (служебные данные Streamline могут расти)"},
    {"DLSS: in step with wgpu on the GPU (a shared fence)", "DLSS: синхронно с wgpu на видеокарте (общий fence)"},
    {"DLSS: no shared fence: the CPU waits", "DLSS: общего fence нет: процессор ждёт видеокарту"},
    {"DLSS: slSetTagForFrame failed (%d)", "DLSS: сбой slSetTagForFrame (%d)"},
    {"DLSS: slEvaluateFeature failed (%d)", "DLSS: сбой slEvaluateFeature (%d)"},
    {"DLSS: %d frames in a row failed; off until the mode is chosen again",
     "DLSS: %d кадров подряд со сбоем; выключен, пока режим не выберут заново"},
    {"DLSS: the video memory budget is spent (Streamline's warning); DLSS goes on",
     "DLSS: бюджет видеопамяти исчерпан (предупреждение Streamline); DLSS продолжает работать"},
    // The start: the server's login, the command line, the content (main.cpp).
    {"Server %s: %s", "Сервер %s: вход не выполнен: %s"},
    {" (the nickname is in use)", " (ник уже занят)"},
    {" (a dispatcher from another computer: the server has no dispatcher password, or not this nick)",
     " (диспетчер с другого компьютера: у сервера нет пароля диспетчера, или ник не тот)"},
    {" (the server takes no new players)", " (сервер не принимает новых игроков)"},
    {" (a wrong dispatcher password)", " (пароль диспетчера не подошёл)"},
    {" (not protocol 101)", " (протокол не 101)"},
    {" (the server takes openRTS %s or newer, this one is %s)", " (серверу нужна openRTS %s или новее, здесь %s)"},
    {" (the server speaks openRTS's protocol 2 alone)", " (сервер понимает только протокол openRTS 2)"},
    {" (code 0x%x)", " (код 0x%x)"},
    {"net: logged in to %s as %s; route %s; season %d, weather %d; %s", "сеть: вход на %s под ником %s; маршрут %s; сезон %d, погода %d; %s"},
    {"net: the dispatcher's console; asking for the world", "сеть: пульт диспетчера; запрашиваем мир у сервера"},
    {"net: waiting for a train: assign one to %s on the dispatcher console", "сеть: ждём поезд: назначьте его игроку %s на пульте диспетчера"},
    {"Server %s closed the connection", "Сервер %s закрыл соединение"},
    {"net: an openRTS server: into the world without a train (the dispatcher may give one, a player may take you as his helper)",
     "сеть: сервер openRTS: вход в мир без поезда (диспетчер может дать поезд, игрок — взять вас помощником)"},
    {"net: train %u assigned; asking for the world", "сеть: назначен поезд %u; запрашиваем мир у сервера"},
    {"net: train %u given to us, run by the server; asking for the world", "сеть: нам дан поезд %u, его ведёт сервер; запрашиваем мир у сервера"},
    {"net: train %u is ours with others; asking for the world", "сеть: поезд %u наш вместе с другими; запрашиваем мир у сервера"},
    {"Server %s will not send the world (0x4703)", "Сервер %s не пришлёт мир (0x4703)"},
    {"Server %s: no train assigned in 30 minutes", "Сервер %s: за 30 минут поезд не назначен"},
    {"Debug view: %s", "Отладочный вид: %s"},
    {"debug view: %s", "отладочный вид: %s"},
    {"Unknown HDR encoding: %s (linear or gamma)", "Неизвестная кодировка HDR: %s (linear или gamma)"},
    {"Unknown --pbr value: %s (on or off)", "Неизвестное значение --pbr: %s (on или off)"},
    {"Unknown --native-sky value: %s (on or off)", "Неизвестное значение --native-sky: %s (on или off)"},
    {"Unknown --sky-light value: %s (on or off)", "Неизвестное значение --sky-light: %s (on или off)"},
    {"Unknown --backend %s (auto, vulkan, dx12, opengl).", "Неизвестное значение --backend: %s (auto, vulkan, dx12, opengl)."},
    {"Unknown --window-mode %s (windowed, borderless, fullscreen).", "Неизвестное значение --window-mode: %s (windowed, borderless, fullscreen)."},
    {"Unknown season: %s", "Неизвестное время года: %s"},
    {"Unknown weather: %s", "Неизвестная погода: %s"},
    {"Unknown viewer option: %s", "Неизвестный параметр командной строки: %s"},
    {"net: the server plays route %s, not %s: %s is opened", "сеть: на сервере маршрут %s, а не %s: открывается %s"},
    {"Cannot read the saved game %s", "Сохранённая игра %s не читается"},
    {"The saved game is from route %s, not %s", "Сохранённая игра — с маршрута %s, а не %s"},
    {"saved game: %s (route %s)", "сохранение: %s (маршрут %s)"},
    {"saved game: %s (route %s, scenario %s)", "сохранение: %s (маршрут %s, сценарий %s)"},
    {"Cannot locate %s (give an existing path, or --root with a route name).",
     "%s не найден (укажите существующий путь или --root с именем маршрута)."},
    {"net: route %s is the RouteID of %s", "сеть: маршрут %s — это RouteID папки %s"},
    {"net: route %s from a mod: %s", "сеть: маршрут %s из мода: %s"},
    {"content: ROUTES/%s mounted onto %s", "контент: ROUTES/%s подключён к %s"},
    {"content: ROUTES/%s mounted onto %s failed: %s", "контент: не удалось подключить ROUTES/%s к %s: %s"},
    {"content: %s -> %s (%zu sources, %zu files)", "контент: %s -> %s (источников: %zu, файлов: %zu)"},
    {"  %s: %s (%zu files)", "  %s: %s (файлов: %zu)"},
    // The content's layers (core::VfsLayer).
    {"base", "основа"},
    {"folder", "папка"},
    {"patch", "заплатка"},
    {"mod", "мод"},
    {"  %s: %s (%zu files) error: %s", "  %s: %s (файлов: %zu) ошибка: %s"},
    {"The server plays route %s: it is not in %s", "На сервере маршрут %s: в %s его нет"},
    {"net: snapshot saved to %s", "сеть: снимок мира сохранён в %s"},
    {"Cannot read %s", "%s не читается"},
    {"snapshot: %s", "снимок мира: %s"},
    {"snapshot: %s: %zu junctions, %zu signal heads, %zu trains", "снимок мира: %s: стрелок %zu, голов светофоров %zu, поездов %zu"},
    {"snapshot: time of day %d:%d%d", "снимок мира: время суток %d:%d%d"},
    {"--activity needs a route", "Для --activity нужен маршрут"},
    {"No scenario %s in %s/RTS_ACT", "Нет сценария %s в %s/RTS_ACT"},
    {"activity: %s: \"%s\", %zu services, %zu events, starts %d:%d%d", "сценарий: %s: «%s», сервисов %zu, событий %zu, начало в %d:%d%d"},
    // The hang watch (hang_watch.cpp) and the graphics' diagnostics (wgpu_context.cpp).
    {"step: %s", "шаг: %s"},
    {"the frame: input and the scene's update", "кадр: ввод и обновление сцены"},
    {"the frame: waiting for the window's image", "кадр: ожидание картинки окна"},
    {"the frame: handing the commands to the video card", "кадр: передача команд видеокарте"},
    {"the frame: showing the image", "кадр: показ картинки"},
    {"closing the game", "закрытие игры"},
    {"the system's file dialog opened", "открыто системное окно выбора файла"},
    {"the system's file dialog closed", "системное окно выбора файла закрыто"},
    {"hang watch: \"%s\" ended after %lld s", "сторож: шаг «%s» закончился через %lld с"},
    {"hang watch: no answer for %lld s at: %s (%s, limit %d s); the main thread waits there, most likely "
     "on the video card's driver",
     "сторож: нет ответа %lld с на шаге: %s (%s, предел %d с); главный поток ждёт там, скорее всего, драйвер видеокарты"},
    {"openRTS does not answer", "openRTS не отвечает"},
    {"openRTS has waited %lld s at: %s.\n\nThe video card's driver (%s) has most likely stopped there. Try another "
     "graphics API: the launcher, Settings, Graphics, Graphics API. Updating the video card's driver may help too.\n\n"
     "The game keeps waiting; if nothing changes, close it in the Task Manager and send the game's log to the "
     "developers.",
     "openRTS ждёт уже %lld с на шаге: %s.\n\nСкорее всего, там остановился драйвер видеокарты (%s). Попробуйте другой "
     "графический API: меню запуска → Настройки → Графика → Графический API. Может помочь и обновление драйвера "
     "видеокарты.\n\nИгра продолжает ждать; если ничего не изменится, закройте её в диспетчере задач и пришлите "
     "журнал игры разработчикам."},
    {"graphics: the GPU's timers off (OPENRTS_GPU_TIMERS=on turns them on)",
     "графика: таймеры видеокарты выключены (OPENRTS_GPU_TIMERS=on включает их)"},
};

} // namespace

std::span<const TextPair> log_window_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
