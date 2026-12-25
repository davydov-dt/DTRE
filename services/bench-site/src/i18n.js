// The site's words: Russian first, English with ?lang=en. The game's own
// Russian where it has the same thing (ui/src/text_benchmark.cpp, text.cpp).

const RU = {
    site: 'openRTS · бенчмарки',
    siteShort: 'бенчмарки openRTS',
    latest: 'Последние результаты',
    benchmark: 'бенчмарк',
    fullBenchmark: 'полный бенчмарк',
    benchmarkTitle: 'Бенчмарк «{0}»',
    fullBenchmarkTitle: 'Полный бенчмарк «{0}»',
    uploaded: 'Отправлен {0}',
    by: 'ник: {0}',
    runAt: 'запущен {0} (по часам игрока)',
    measure: 'замер {0} с',
    partsOf: 'частей: {0}, по {1} с',
    frames: 'кадров: {0}',
    lowest: 'FPS',
    fps: 'FPS',
    low1: '1% low',
    low01: '0,1% low',
    p50: 'Медиана кадра',
    p95: 'P95 кадра',
    p99: 'P99 кадра',
    worst: 'Худший кадр',
    ms: '{0} мс',
    sec: '{0} с',
    gb: '{0} ГБ',
    mb: '{0} МБ',
    frameTitle: 'Кадр',
    frameTimes: 'Время кадра',
    cpuFrame: 'Процессор',
    cpuStages: 'Процессор по шагам, мс',
    cpuFrameNote: 'стадии кадра, кроме ожидания картинки окна',
    update: 'из них обновление сцены',
    wait: 'Ожидание видеокарты',
    waitNote: 'ожидание картинки окна',
    gpuFrame: 'Видеокарта',
    gpuNotTimed: 'не замерено (нет таймеров с этим графическим API)',
    boundGpu: 'Скорее всего, упирается в видеокарту',
    boundCpu: 'Скорее всего, упирается в процессор',
    boundNote: 'по средним временам кадра: подсказка, не профиль',
    byTurns: 'Процессор и видеокарта работают по очереди: кадр {0} мс ≈ процессор {1} + видеокарта {2} мс, обычно они перекрываются.',
    byTurnsRun: 'Диагностика: почти во всех частях процессор ждёт видеокарту каждый кадр. Проверьте в панели NVIDIA «Режим низкой задержки» (не «Ультра») и «Способ презентации Vulkan/OpenGL» (не «слоями через DXGI»), сравните полный экран и DirectX 12.',
    computer: 'Компьютер',
    processor: 'Процессор',
    cpuId: 'Процессор по CPUID',
    cpuIdValue: '{0}, семейство {1}, модель {2}, степпинг {3}',
    pciId: 'PCI ID видеокарты',
    monitor: 'Монитор',
    hz: '{0} Гц',
    threads: 'Потоков',
    ram: 'Оперативная память',
    os: 'Система',
    videoCard: 'Видеокарта',
    api: 'Графический API',
    driver: 'Драйвер',
    vram: 'Видеопамять карты',
    vramBudget: 'Бюджет видеопамяти Windows',
    settings: 'Настройки',
    resolution: 'Разрешение',
    window: 'Окно',
    renderer: 'Рендер',
    preset: 'Пресет',
    aa: 'Сглаживание',
    hdr: 'HDR',
    grass: 'Трава',
    drawDistance: 'Дальность прорисовки',
    yes: 'да',
    no: 'нет',
    memory: 'Память',
    loadTime: 'Загрузка (от запуска игры)',
    peakCommit: 'Память процесса, пик',
    peakWorkingSet: 'Рабочий набор, пик',
    vramPeak: 'Видеопамять, пик за замер',
    background: 'Окно было за другим окном {0} с из замера: числа могут быть ниже.',
    passes: 'Проходы видеокарты',
    passesNote: 'среднее за кадр и P95, самые дорогие первыми',
    pass: 'Проход',
    mean: 'Среднее',
    p95short: 'P95',
    noPasses: 'Проходы не замерены (нет таймеров с этим графическим API).',
    draws: 'Вызовы отрисовки',
    drawsMean: 'Вызовов отрисовки за кадр',
    drawsMax: 'наибольшее',
    dispatches: 'Вычислительных запусков за кадр',
    loading: 'Загрузка во время замера',
    loadingNone: 'Во время замера ничего не загружалось и не компилировалось.',
    textures: 'Текстуры',
    models: 'Модели',
    pipelines: 'Конвейеры',
    shaders: 'Шейдеры',
    compile: 'Компиляция',
    compileLongest: 'самая долгая',
    loadingFrames: 'Кадров с загрузкой или компиляцией',
    settle: 'Ожидание перед замером',
    settleCut: '{0} с (обрезано: загрузка ещё шла)',
    parts: 'Части',
    part: 'Часть',
    costliest: 'Самый дорогой проход',
    graph: 'График времени кадров',
    graphOf: 'График: {0}',
    partDetails: 'Подробно: кадр, настройки, проходы видеокарты, загрузка, память',
    graphNote: 'Столбик графика — {0} с замера: среднее, самый быстрый и самый медленный кадр в нём посчитала игра, сами кадры остались на компьютере игрока. Шкала до {1} мс (P99 кадров + 30 %); более долгие кадры срезаны сверху, их время — в подсказке и таблице.',
    graphScaleOwn: 'У каждой части своя шкала.',
    legendFrame: 'кадр: среднее, полоса — от самого быстрого до самого медленного',
    legendCpu: 'процессор',
    legendGpu: 'видеокарта',
    legendLoad: 'кадры с загрузкой или компиляцией',
    legend60: '60 FPS (16,7 мс)',
    chartLabel: 'График времени кадров по секундам замера: {0}',
    tableView: 'Таблица графика',
    tableSecond: 'Секунды',
    tableFrames: 'Кадров',
    tableMean: 'Кадр, мс',
    tableRange: 'Быстрый–медленный, мс',
    tableCpu: 'Процессор, мс',
    tableGpu: 'Видеокарта, мс',
    tableLoad: 'С загрузкой',
    tipSeconds: '{0}–{1} с',
    tipFrame: 'кадр',
    tipRange: 'от {0} до {1}',
    tipCpu: 'процессор',
    tipGpu: 'видеокарта',
    tipFrames: 'кадров',
    tipLoad: 'с загрузкой',
    raw: 'Исходный JSON',
    rawNote: 'всё, что прислала игра: итоги и график по столбикам, не каждый кадр',
    notes: 'Заметки',
    deleteNote: 'Удалить результат может только тот, кто его отправил: в игре, вкладка «Бенчмарк», кнопка «Удалить с сайта».',
    privacy: 'Что хранится: числа замера, части компьютера (процессор, видеокарта, память, Windows), настройки и график времени кадров по столбикам (сами кадры остаются на компьютере игрока) и ник, если его ввели. IP-адрес не хранится и не пишется в журналы. Отправка — только кнопкой в игре; удаление — там же.',
    howTo: 'Как попасть сюда: в игре, вкладка «Бенчмарк», запустить бенчмарк и нажать «Отправить на сайт».',
    filterGpu: 'Видеокарта',
    filterVersion: 'Версия',
    filterAll: 'все',
    filterShow: 'Показать',
    colWhen: 'Когда',
    colNick: 'Ник',
    colWhat: 'Что',
    colGpu: 'Видеокарта',
    colCpu: 'Процессор',
    colResolution: 'Разрешение',
    colFps: 'FPS',
    colLow1: '1% low',
    colVersion: 'Версия',
    fullRange: 'части: {0}–{1}',
    none: 'Результатов пока нет.',
    newer: '← Новее',
    older: 'Старше →',
    notFound: 'Такого результата нет',
    notFoundText: 'Его не было или его удалили.',
    back: 'Ко всем результатам',
    language: 'English',
    languageHref: 'en',
    newRenderer: 'новый рендер',
    rtsRenderer: 'рендер RTS',
    newRendererPreset: 'новый рендер, {0}',
    ownSettings: 'свои настройки',
    defaults: 'по умолчанию',
    noAa: 'без сглаживания',
    windowed: 'в окне',
    borderless: 'окно без рамки',
    fullscreen: 'полный экран',
    ogFull: 'Полный бенчмарк: {0}',
    ogNormal: '1% low {0} · 0,1% low {1} · {2}',
    discordNormal: '**openRTS {0} · бенчмарк «{1}»**',
    discordFull: '**openRTS {0} · полный бенчмарк «{1}»**',
    discordBy: ' · от {0}',
    discordFps: 'FPS **{0}** · 1% low **{1}** · 0,1% low **{2}**',
};

const EN = {
    site: 'openRTS · benchmarks',
    siteShort: 'openRTS benchmarks',
    latest: 'The latest results',
    benchmark: 'benchmark',
    fullBenchmark: 'full benchmark',
    benchmarkTitle: 'Benchmark "{0}"',
    fullBenchmarkTitle: 'Full benchmark "{0}"',
    uploaded: 'Sent {0}',
    by: 'nick: {0}',
    runAt: 'run {0} (the player\'s clock)',
    measure: 'measured {0} s',
    partsOf: '{0} parts of {1} s',
    frames: '{0} frames',
    lowest: 'FPS',
    fps: 'FPS',
    low1: '1% low',
    low01: '0.1% low',
    p50: 'Median frame',
    p95: 'P95 frame',
    p99: 'P99 frame',
    worst: 'Worst frame',
    ms: '{0} ms',
    sec: '{0} s',
    gb: '{0} GB',
    mb: '{0} MB',
    frameTitle: 'The frame',
    frameTimes: 'Frame time',
    cpuFrame: 'Processor',
    cpuStages: 'Processor by stages, ms',
    cpuFrameNote: 'the frame\'s stages but the wait for the window\'s image',
    update: 'of it the scene\'s update',
    wait: 'Waiting for the video card',
    waitNote: 'the wait for the window\'s image',
    gpuFrame: 'Video card',
    gpuNotTimed: 'not timed (no timers with this graphics API)',
    boundGpu: 'Most likely held back by the video card',
    boundCpu: 'Most likely held back by the processor',
    boundNote: 'from the frame\'s mean times: a hint, not a profile',
    byTurns: 'The processor and the video card take turns: a frame of {0} ms ≈ processor {1} + video card {2} ms, where they usually overlap.',
    byTurnsRun: 'Diagnostics: in nearly every part the processor waits for the video card each frame. Check NVIDIA\'s "Low latency mode" (not "Ultra") and "Vulkan/OpenGL present method" (not "Prefer layered on DXGI swapchain"), compare full screen and DirectX 12.',
    computer: 'The computer',
    processor: 'Processor',
    cpuId: 'Processor by CPUID',
    cpuIdValue: '{0}, family {1}, model {2}, stepping {3}',
    pciId: 'Video card\'s PCI ID',
    monitor: 'Monitor',
    hz: '{0} Hz',
    threads: 'Threads',
    ram: 'Memory',
    os: 'System',
    videoCard: 'Video card',
    api: 'Graphics API',
    driver: 'Driver',
    vram: 'The card\'s video memory',
    vramBudget: 'Windows\'s video memory budget',
    settings: 'The settings',
    resolution: 'Resolution',
    window: 'Window',
    renderer: 'Renderer',
    preset: 'Preset',
    aa: 'Anti-aliasing',
    hdr: 'HDR',
    grass: 'Grass',
    drawDistance: 'Draw distance',
    yes: 'yes',
    no: 'no',
    memory: 'Memory',
    loadTime: 'Loading (from the game\'s start)',
    peakCommit: 'The process\'s memory, peak',
    peakWorkingSet: 'Working set, peak',
    vramPeak: 'Video memory, peak during the measure',
    background: 'The window was behind another for {0} s of the measure: the numbers may be lower.',
    passes: 'The video card\'s passes',
    passesNote: 'the mean a frame and P95, the costliest first',
    pass: 'Pass',
    mean: 'Mean',
    p95short: 'P95',
    noPasses: 'The passes were not timed (no timers with this graphics API).',
    draws: 'Draw calls',
    drawsMean: 'Draw calls a frame',
    drawsMax: 'the most',
    dispatches: 'Compute dispatches a frame',
    loading: 'Loading during the measure',
    loadingNone: 'Nothing was loaded or compiled during the measure.',
    textures: 'Textures',
    models: 'Models',
    pipelines: 'Pipelines',
    shaders: 'Shaders',
    compile: 'Compiling',
    compileLongest: 'the longest',
    loadingFrames: 'Frames with an upload or a compile',
    settle: 'Wait before the measure',
    settleCut: '{0} s (cut: still loading)',
    parts: 'The parts',
    part: 'Part',
    costliest: 'The costliest pass',
    graph: 'The frame times\' graph',
    graphOf: 'Graph: {0}',
    partDetails: 'In detail: the frame, the settings, the video card\'s passes, the loading, the memory',
    graphNote: 'A column of the graph is {0} s of the measure: its mean, fastest and slowest frame were worked out by the game; the frames themselves stay on the player\'s computer. The scale tops at {1} ms (the frames\' P99 + 30 %); longer frames are cut at the top: their times are in the tooltip and the table.',
    graphScaleOwn: 'Each part has its own scale.',
    legendFrame: 'frame: the mean, the band from the fastest to the slowest',
    legendCpu: 'processor',
    legendGpu: 'video card',
    legendLoad: 'frames with an upload or a compile',
    legend60: '60 FPS (16.7 ms)',
    chartLabel: 'Frame times over the measure\'s seconds: {0}',
    tableView: 'The graph as a table',
    tableSecond: 'Seconds',
    tableFrames: 'Frames',
    tableMean: 'Frame, ms',
    tableRange: 'Fastest–slowest, ms',
    tableCpu: 'Processor, ms',
    tableGpu: 'Video card, ms',
    tableLoad: 'With loading',
    tipSeconds: '{0}–{1} s',
    tipFrame: 'frame',
    tipRange: 'from {0} to {1}',
    tipCpu: 'processor',
    tipGpu: 'video card',
    tipFrames: 'frames',
    tipLoad: 'with loading',
    raw: 'The raw JSON',
    rawNote: 'everything the game sent: the numbers and the graph in columns, not every frame',
    notes: 'Notes',
    deleteNote: 'Only the one who sent a result can delete it: in the game, the Benchmark tab, "Delete from the site".',
    privacy: 'What is kept: the measure\'s numbers, the computer\'s parts (processor, video card, memory, Windows), the settings and the frame times\' graph in columns (the frames themselves stay on the player\'s computer), and a nick when one was typed. No IP address is kept or written to logs. Sent only with the game\'s button; deleted there too.',
    howTo: 'How to get here: in the game, the Benchmark tab, run the benchmark and press "Send to the site".',
    filterGpu: 'Video card',
    filterVersion: 'Version',
    filterAll: 'all',
    filterShow: 'Show',
    colWhen: 'When',
    colNick: 'Nick',
    colWhat: 'What',
    colGpu: 'Video card',
    colCpu: 'Processor',
    colResolution: 'Resolution',
    colFps: 'FPS',
    colLow1: '1% low',
    colVersion: 'Version',
    fullRange: 'parts: {0}–{1}',
    none: 'No results yet.',
    newer: '← Newer',
    older: 'Older →',
    notFound: 'No such result',
    notFoundText: 'There was none, or it was deleted.',
    back: 'All the results',
    language: 'Русский',
    languageHref: 'ru',
    newRenderer: 'new renderer',
    rtsRenderer: 'RTS renderer',
    newRendererPreset: 'new renderer, {0}',
    ownSettings: 'own settings',
    defaults: 'defaults',
    noAa: 'no anti-aliasing',
    windowed: 'in a window',
    borderless: 'borderless window',
    fullscreen: 'full screen',
    ogFull: 'Full benchmark: {0}',
    ogNormal: '1% low {0} · 0.1% low {1} · {2}',
    discordNormal: '**openRTS {0} · benchmark "{1}"**',
    discordFull: '**openRTS {0} · full benchmark "{1}"**',
    discordBy: ' · by {0}',
    discordFps: 'FPS **{0}** · 1% low **{1}** · 0.1% low **{2}**',
};

const SCENES = {
    'uspensk-flight': { ru: 'Успенск: пролёт над станцией', en: 'Uspensk: a flight over the station' },
    'novokuznetsk-night': { ru: 'Новокузнецк: большая станция ночью', en: 'Novokuznetsk: a big station at night' },
};

const PRESETS = {
    low: { ru: 'Низкие', en: 'Low' },
    medium: { ru: 'Средние', en: 'Medium' },
    high: { ru: 'Высокие', en: 'High' },
    ultra: { ru: 'Ультра', en: 'Ultra' },
    watt_burning: { ru: 'Ваттосжигающие', en: 'Watt-burning' },
};

// The video card's passes (renderer/src/gpu_pass_timer.cpp), the game's Russian.
const PASSES_RU = {
    'sun shadows': 'тени солнца',
    'cab shadow map': 'карта теней кабины',
    'lamp shadows': 'тени фонарей',
    'depth pre-pass': 'проход глубины',
    'GTAO': 'GTAO',
    'GTAO blur': 'размытие GTAO',
    'light clusters': 'кластеры света',
    'clouds': 'облака',
    'cloud shadows': 'тени облаков',
    'sky table': 'таблица неба',
    'main pass': 'основной проход',
    'depth copy': 'копия глубины',
    'bloom lights': 'огни для bloom',
    'bloom': 'bloom',
    'light shafts': 'объёмные лучи',
    'tone curve': 'тональная кривая',
    'interface': 'интерфейс',
    'sky probe': 'проба неба',
    'sky light': 'свет неба',
    'auto exposure': 'автоэкспозиция',
    'sun shadows\' cache': 'кэш теней солнца',
    'ray shadows': 'тени лучами',
    'sky by rays': 'небо лучами',
    'rays\' denoiser': 'шумоподавление лучей',
    'light kept for rays': 'свет кадра для лучей',
    'light kept in the world': 'свет, запомненный в мире',
    'snow in the wind\'s eddies': 'снег в вихрях ветра',
    'the snow\'s shelters': 'укрытия от снега',
    'the air round the eye': 'воздух вокруг камеры',
    'reflections by rays': 'отражения лучами',
    'rain and snow lit': 'освещение дождя и снега',
};

// The parts' notes (viewer/src/window_viewer.cpp), the game's Russian.
const NOTES_RU = {
    'This video card has no ray tracing here: the preset\'s ray effects were not drawn.':
        'У этой видеокарты здесь нет трассировки лучей: лучевые эффекты пресета не рисовались.',
    'The new renderer does not draw with OpenGL: the RTS renderer alone was measured.':
        'Новый рендер не рисует через OpenGL: замерен только рендер RTS.',
    'The RTS renderer\'s video memory includes the new renderer\'s textures, loaded for the parts after it.':
        'Видеопамять рендера RTS включает текстуры нового рендера, загруженные для следующих частей.',
    'The measure may have been distorted by other programs\' load on the video card.':
        'Замер мог быть искажён посторонней нагрузкой на видеокарту.',
    'The window was out of focus in part of the measure: Windows may slow a window in the background.':
        'Часть замера окно было без фокуса: Windows может замедлять фоновые окна.',
    // viewer/src/benchmark_site.cpp: the computer's facts the site has no field for (2026-12-21).
    'An integrated video card: it draws in the computer\'s memory.':
        'Встроенная видеокарта: рисует в общей памяти компьютера.',
    'Measured on battery: Windows may slow a laptop then.':
        'Замер от батареи: Windows может замедлять ноутбук.',
    // viewer/src/benchmark.hpp: vsync_note (2026-12-23).
    "The FPS was held at the monitor's refresh rate: vertical sync or a frame cap is on in the video card's settings (NVIDIA, AMD). Turn them off there for the benchmark.":
        'FPS упёрся в частоту монитора: в настройках видеокарты (NVIDIA, AMD) включена вертикальная синхронизация или ограничение кадров. Для бенчмарка выключите их там.',
};
// The CPU's stages (viewer/src/window_viewer.cpp: frame_stage_names).
const STAGES = {
    update: { ru: 'обновление сцены', en: 'scene update' },
    panel: { ru: 'панель', en: 'panel' },
    wait: { ru: 'ожидание картинки окна', en: 'waiting for the window\'s image' },
    begin: { ru: 'начало кадра', en: 'frame start' },
    backgr: { ru: 'небо и рельеф', en: 'sky and terrain' },
    cull: { ru: 'отбор', en: 'culling' },
    prepare: { ru: 'подготовка', en: 'preparing' },
    effects: { ru: 'эффекты', en: 'effects' },
    models: { ru: 'модели', en: 'models' },
    foregr: { ru: 'передний план', en: 'overlays' },
    end: { ru: 'конец прохода', en: 'main pass end' },
    post: { ru: 'после прохода', en: 'after the pass' },
    encode: { ru: 'запись команд', en: 'encoding' },
    join: { ru: 'ожидание потоков', en: 'waiting for workers' },
    submit: { ru: 'отправка и показ', en: 'submit and present' },
};
// An integrated card's shared memory, and a pause with the window out of
// focus (viewer/src/benchmark_site.cpp, 2026-12-21).
const INTEGRATED = /^An integrated video card: it draws in the computer's memory, up to ([\d.]+) GB of it\.$/;
const integratedRu = (text) => {
    const m = INTEGRATED.exec(text);
    return m ? `Встроенная видеокарта: рисует в общей памяти компьютера, до ${m[1].replace('.', ',')} ГБ.` : null;
};
const PAUSED = /^The measure paused for (\d+) s while the window was out of focus\.$/;
const pausedRu = (text) => {
    const m = PAUSED.exec(text);
    return m ? `Замер стоял на паузе ${m[1]} с, пока окно было без фокуса.` : null;
};
// Other programs' load on the video card in numbers (viewer/src/gpu_busy.cpp,
// foreign_load_numbers_note): the game's note with its numbers.
const FOREIGN_LOAD = /^Other programs on the video card: (\d+) % on average, (\d+) % at most, (\d+) s of (\d+) above (\d+) %\.$/;
const foreignLoadRu = (text) => {
    const m = FOREIGN_LOAD.exec(text);
    return m ? `Посторонняя нагрузка на видеокарту: в среднем ${m[1]} %, до ${m[2]} %, ${m[3]} с из ${m[4]} выше ${m[5]} %.` : null;
};
// The window out of focus in numbers (viewer/src/benchmark.cpp,
// behind_numbers_note): the upload's note for a part marked so.
const OUT_OF_FOCUS = /^The window was out of focus for (\d+) s of (\d+) \((\d+) frames\)\.$/;
const outOfFocusRu = (text) => {
    const m = OUT_OF_FOCUS.exec(text);
    return m ? `Окно было без фокуса ${m[1]} с из ${m[2]} (кадров: ${m[3]}).` : null;
};
// A part's notes say it was out of focus: its seconds' line (background_s)
// is said by them.
export const outOfFocusNoted = (notes) => notes.some((note) => OUT_OF_FOCUS.test(note));

export const LANGS = ['ru', 'en'];

export function pickLang(url) {
    return url.searchParams.get('lang') === 'en' ? 'en' : 'ru';
}

export function translator(lang) {
    const table = lang === 'en' ? EN : RU;
    const t = (key, ...args) => {
        const text = table[key] ?? RU[key] ?? key;
        return text.replace(/\{(\d)\}/g, (_, i) => String(args[Number(i)] ?? ''));
    };
    // Numbers: Russian with a decimal comma and thin spaces in thousands,
    // English with a point and commas.
    const num = (x, digits = 0) => {
        if (x === null || x === undefined || !Number.isFinite(x)) return '–';
        const fixed = Math.abs(x).toFixed(digits);
        const [whole, frac] = fixed.split('.');
        const sep = lang === 'en' ? ',' : '\u202f';
        const grouped = whole.length > 4 ? whole.replace(/\B(?=(\d{3})+(?!\d))/g, sep) : whole;
        return (x < 0 ? '−' : '') + grouped + (frac ? (lang === 'en' ? '.' : ',') + frac : '');
    };
    const scene = (key) => SCENES[key]?.[lang] ?? key;
    const preset = (key) => PRESETS[key]?.[lang] ?? (key === 'custom' ? t('ownSettings') : key === 'default' ? t('defaults') : key);
    const pass = (name) => (lang === 'en' ? name : PASSES_RU[name] ?? name);
    const stage = (name) => STAGES[name]?.[lang] ?? name;
    const note = (text) =>
        lang === 'en' ? text : NOTES_RU[text] ?? foreignLoadRu(text) ?? outOfFocusRu(text) ?? integratedRu(text) ?? pausedRu(text) ?? text;
    const windowName = (key) => t(key === 'fullscreen' ? 'fullscreen' : key === 'borderless' ? 'borderless' : 'windowed');
    const aa = (key) => {
        if (key.startsWith('msaa-')) return key === 'msaa-1' ? t('noAa') : `MSAA ${key.slice(5)}x`;
        if (key === 'taa') return 'TAA';
        if (key.startsWith('taau-')) return `TAAU ${key.slice(5)} %`;
        if (key === 'dlaa') return 'DLAA';
        const dlss = { 'dlss-quality': 'Quality', 'dlss-balanced': 'Balanced', 'dlss-performance': 'Performance', 'dlss-ultra-performance': 'Ultra Performance' };
        if (dlss[key]) return `DLSS ${dlss[key]}`;
        return key;
    };
    // A part's name: "рендер RTS", "новый рендер, Высокие".
    const part = (settings) => {
        if (settings.renderer !== 'new') return t('rtsRenderer');
        return PRESETS[settings.preset] ? t('newRendererPreset', preset(settings.preset)) : t('newRenderer');
    };
    return { lang, t, num, scene, preset, pass, stage, note, windowName, aa, part };
}
