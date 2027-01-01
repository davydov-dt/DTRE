// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// The Russian of openRTS's sky's settings: its air (viewer/src/atmosphere_ui.cpp,
// renderer::Atmosphere): the presets, the sliders, what colours a sunset.

#include "text_tables.hpp"

#include <iterator>

namespace openrts::ui {
namespace {

constexpr TextPair texts[] = {
    {"Atmosphere: the colours of the sky and sunsets", "Атмосфера: цвет неба и закатов"},
    // The presets and what each shows.
    {"As on Earth", "Как на Земле"},
    {"Haze", "Дымка"},
    {"Wildfire smoke", "Дым пожаров"},
    {"After a volcanic eruption", "После извержения вулкана"},
    {"Clean mountain air", "Чистый горный воздух"},
    {"Raspberry sunset", "Малиновый закат"},
    {"custom##atmosphere", "своя##atmosphere"},
    {"A clear summer day: a blue sky, a yellow and orange sunset. The sky as openRTS has always drawn it.",
     "Ясный летний день: голубое небо, жёлто-оранжевый закат. Таким небо openRTS было всегда."},
    {"Summer haze, dust, moist air: a paler sky, a dull orange sun low down, the distance hazy.",
     "Летняя дымка, пыль, влажный воздух: небо бледнее, низкое солнце тускло-оранжевое, даль в дымке."},
    {"Smoke of forest fires: its small particles take blue light more than red, so the sun is red even high up and the sky brown.",
     "Дым лесных пожаров: его мелкие частицы гасят синий свет сильнее красного, поэтому солнце красное даже высоко, а небо бурое."},
    {"Droplets of sulphuric acid some 20 km up (as after the Pinatubo eruption, 1991): when the sun has set they are still lit and glow pink "
     "and lilac.",
     "Капельки серной кислоты на высоте около 20 км (как после извержения Пинатубо в 1991 году): солнце уже зашло, а они ещё освещены и "
     "светятся розовым и сиреневым."},
    {"As high in the mountains: less air, next to no dust: a deep blue sky, a white sun, a yellower sunset.",
     "Как высоко в горах: воздуха меньше, пыли почти нет — тёмно-синее небо, белое солнце, закат желтее."},
    {"For fun, not from the Earth: much ozone and a volcanic layer: by day a lilac-blue sky, after sunset raspberry over a red horizon.",
     "Для красоты, на Земле такого нет: много озона и вулканический слой — днём сиренево-голубое небо, после заката малиновое над красным "
     "горизонтом."},
    {"Your own: set by the sliders below.", "Своя: настроена ползунками ниже."},
    // The sliders.
    {"Air: the sky's blue (less: as in the mountains; more: a whiter sky, a redder sunset)",
     "Воздух: синева неба (меньше — как в горах; больше — небо белёсее, закат краснее)"},
    {"Haze and dust near the ground (a paler sky, a dimmer sun, the distance hazy)",
     "Дымка и пыль у земли (небо бледнее, солнце тусклее, даль в дымке)"},
    {"How high the haze reaches", "До какой высоты поднимается дымка"},
    {"Haze particles: 0 large (a white haze), 2 small (smoke: a red sun even high up)",
     "Частицы дымки: 0 — крупные (белая дымка), 2 — мелкие (дым: солнце красное даже высоко)"},
    {"Soot in the haze: light it takes in, not scatters (a darker, duller sky and sun)",
     "Сажа в дымке: свет поглощается, а не рассеивается (небо и солнце темнее и тусклее)"},
    {"Ozone: it takes orange light, the twilight stays blue and turns purple",
     "Озон: поглощает оранжевый свет, сумерки остаются синими и становятся фиолетовыми"},
    {"Volcanic layer in the stratosphere: crimson and lilac twilight (0.1 .. 0.2: as after Pinatubo, 1991; 0: none)",
     "Вулканический слой в стратосфере: малиновые и сиреневые сумерки (0,1–0,2 — как после Пинатубо в 1991 году; 0 — слоя нет)"},
    {"How high the volcanic layer is", "Высота вулканического слоя"},
    {"Visibility near the ground: %.0f km", "Видимость у земли: %.0f км"},
    {"What colours a sunset: a low sun's light crosses some forty times more air than a high one's, and the air scatters blue light away "
     "first, so yellow, orange and red are left. Haze and dust dim the sun and pale the sky; the smaller their particles, the redder the sun. "
     "Ozone takes orange light and keeps the twilight sky blue; droplets high up after a volcano stay lit after the sun has set and glow "
     "crimson and lilac. Clouds lit from below by the low sun take its colour. Under a thick overcast the light is grey.",
     "От чего зависит цвет заката: свет низкого солнца проходит примерно в сорок раз больше воздуха, чем свет высокого, а воздух первым "
     "рассеивает в стороны синий свет — остаются жёлтый, оранжевый и красный. Дымка и пыль делают солнце тусклее, а небо бледнее; чем мельче "
     "их частицы, тем краснее солнце. Озон поглощает оранжевый свет и оставляет сумеречное небо синим; капельки высоко в стратосфере после "
     "извержения вулкана остаются освещёнными после захода солнца и светятся малиновым и сиреневым. Облака, освещённые снизу низким солнцем, "
     "принимают его цвет. Под сплошной облачностью свет серый."},
};

} // namespace

std::span<const TextPair> sky_texts() {
    return texts;
}

} // namespace openrts::ui
