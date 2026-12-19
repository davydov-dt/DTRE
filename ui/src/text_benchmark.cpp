// The benchmark in Russian (docs/benchmark.md): the launcher's Benchmark tab
// (game/src/launcher.cpp), the game's measure and its log
// (viewer/src/window_viewer.cpp, main.cpp), the result's message for Discord
// (viewer/src/benchmark.cpp). The key is the English text as the code writes
// it (tr, trf), printf conversions kept in their order.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    // The scenes (benchmark.cpp's table).
    {"Uspensk: a flight over the station", "Успенск: пролёт над станцией"},
    // The message for Discord (benchmark.cpp).
    {"preset \"%s\"", "пресет «%s»"},
    {"own settings", "свои настройки"},
    {"full screen", "полный экран"},
    {"borderless window", "окно без рамки"},
    {"in a window", "в окне"},
    {"**openRTS %s · benchmark \"%s\"**", "**openRTS %s · бенчмарк «%s»**"},
    {"FPS **%.0f** · 1%% low **%.0f** · 0.1%% low **%.0f** (%.0f s, %llu frames)",
     "FPS **%.0f** · 1%% low **%.0f** · 0,1%% low **%.0f** (%.0f с, кадров: %llu)"},
    {"Frame: median %.1f ms · P95 %.1f · P99 %.1f · worst %.1f", "Кадр: медиана %.1f мс · P95 %.1f · P99 %.1f · худший %.1f"},
    {"Frame time: processor %.1f ms (the scene's update %.1f) · video card %.1f ms",
     "Время кадра: процессор %.1f мс (обновление сцены %.1f) · видеокарта %.1f мс"},
    {"Frame time: processor %.1f ms (the scene's update %.1f) · waiting for the video card %.1f ms",
     "Время кадра: процессор %.1f мс (обновление сцены %.1f) · ожидание видеокарты %.1f мс"},
    {"most likely held back by the video card", "скорее всего, упирается в видеокарту"},
    {"most likely held back by the processor", "скорее всего, упирается в процессор"},
    {"Loading %.1f s · memory at most %.1f GB · video memory %.1f of %.1f GB",
     "Загрузка %.1f с · память до %.1f ГБ · видеопамять %.1f из %.1f ГБ"},
    {"Loading %.1f s · memory at most %.1f GB", "Загрузка %.1f с · память до %.1f ГБ"},
    {"Processor: %s (%d threads) · RAM %.0f GB · %s", "Процессор: %s (потоков: %d) · ОЗУ %.0f ГБ · %s"},
    {"Video card: %s · %s", "Видеокарта: %s · %s"},
    {"Video card: %s · %s · driver %s", "Видеокарта: %s · %s · драйвер %s"},
    {"new renderer", "новый рендер"},
    {"RTS renderer", "рендер RTS"},
    {"grass", "трава"},
    {"draw distance %d m", "дальность %d м"},
    {"Settings: %s", "Настройки: %s"},
    {"The window was behind another for %.0f s of the measure: the numbers may be lower.",
     "Окно было за другим окном %.0f с из замера: числа могут быть ниже."},
    // The game: its options, the measure on the screen, the log (main.cpp, window_viewer.cpp).
    {"unknown benchmark scene: %s", "неизвестная сцена бенчмарка: %s"},
    {"Benchmark: loading the scene", "Бенчмарк: загрузка сцены"},
    {"Benchmark: warming up", "Бенчмарк: прогрев"},
    {"Benchmark: measuring, %d of %d s", "Бенчмарк: замер, %d из %d с"},
    {"Benchmark: done", "Бенчмарк: готово"},
    {"benchmark: %.0f FPS, 1%% low %.0f, 0.1%% low %.0f, P99 %.1f ms; the result in %s",
     "бенчмарк: %.0f FPS, 1%% low %.0f, 0,1%% low %.0f, P99 %.1f мс; результат в %s"},
    {"benchmark: the result could not be written to %s", "бенчмарк: не удалось записать результат в %s"},
    // The launcher's tab (launcher.cpp).
    {"Benchmark", "Бенчмарк"},
    {"Run the benchmark", "Запустить бенчмарк"},
    {"The benchmark is running: the scene loads, then the camera flies for %d s and the game closes by itself.",
     "Идёт бенчмарк: сцена загружается, потом камера летит %d с, и игра закроется сама."},
    {"The benchmark is done: %.0f FPS, 1%% low %.0f. Copy the result for Discord below.",
     "Бенчмарк готов: %.0f FPS, 1%% low %.0f. Скопируйте результат для Discord ниже."},
    {"The benchmark is done, but its result could not be read.", "Бенчмарк закончен, но его результат не прочитался."},
    {"The benchmark did not finish: the game was closed before the measure's end.", "Бенчмарк не закончен: игру закрыли до конца замера."},
    {"The benchmark did not finish: the game ended with code %lu (see openrts.log in %s).",
     "Бенчмарк не закончен: игра завершилась с кодом %lu (см. openrts.log в %s)."},
    {"Give the RTS folder in Settings.", "Укажите папку RTS в настройках."},
    {"The route %s is not in the RTS folder.", "Маршрута %s нет в папке RTS."},
    {"%d s of flight after the loading, with the settings of the Graphics tab", "%d с полёта после загрузки, с настройками вкладки «Графика»"},
    {"The benchmark shows how openRTS runs on this computer: the game opens a fixed scene, the camera flies over the station, and the "
     "game closes by itself. It runs with the settings of the Graphics tab, without sound, the vertical sync and the FPS limit.",
     "Бенчмарк показывает, как openRTS работает на этом компьютере: игра открывает одну и ту же сцену, камера пролетает над "
     "станцией, и игра закрывается сама. Он идёт с настройками вкладки «Графика», без звука, без вертикальной синхронизации и "
     "ограничения FPS."},
    {"Then press \"Copy for Discord\" and paste the message in our Discord: the numbers, the computer and the settings in one "
     "message. Nothing is sent by the game itself.",
     "Потом нажмите «Скопировать для Discord» и вставьте сообщение в наш Discord: числа, компьютер и настройки одним "
     "сообщением. Сама игра ничего никуда не отправляет."},
    {" (no route %s)", " (нет маршрута %s)"},
    {"%s: %d s of flight at %.0f km/h, 7 m over the line, over a tile's edge; noon, summer, clear.",
     "%s: %d с полёта на %.0f км/ч в 7 м над путями, через границу тайла; полдень, лето, ясно."},
    {"the new renderer", "новый рендер"},
    {"the RTS renderer", "рендер RTS"},
    {"Now: %s, MSAA %dx%s. The Graphics tab changes them.", "Сейчас: %s, MSAA %dx%s. Меняются на вкладке «Графика»."},
    {"Results", "Результаты"},
    {"No results yet: run the benchmark with the button below.", "Результатов пока нет: запустите бенчмарк кнопкой внизу."},
    {"When", "Когда"},
    {"%.1f ms", "%.1f мс"},
    {"new", "новый"},
    {"Copy for Discord", "Скопировать для Discord"},
    {"Copied: paste it in a Discord channel with Ctrl+V.", "Скопировано: вставьте в канал Discord через Ctrl+V."},
    {"Open the results folder", "Открыть папку результатов"},
};

} // namespace

std::span<const TextPair> benchmark_texts() {
    return {texts, std::size(texts)};
}

} // namespace openrts::ui
