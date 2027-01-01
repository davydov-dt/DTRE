// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "catalogue.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>

#include <openrts/pneumatics/car.hpp>
#include <openrts/pneumatics/driver_valve_395.hpp>
#include <openrts/pneumatics/epk_150.hpp>
#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/params.hpp>
#include <openrts/pneumatics/units.hpp>
#include <openrts/simulation/pneumatic_devices.hpp>
#include <openrts/simulation/train.hpp>

#include "stock.hpp"

namespace openrts::tool {

namespace {

namespace pn = pneumatics;
using Handle = simulation::DriverHandles::BrakeHandle;

constexpr double inf = std::numeric_limits<double>::infinity();
constexpr double never = std::numeric_limits<double>::quiet_NaN();
constexpr double tick = simulation::train_step;

// ---- the references ---------------------------------------------------------------

// What each run must come to. Pressures in atm (kgf/cm²) over the
// atmosphere, as the testers and the gauges have them; a source's MPa / 0.0981.
struct Reference {
    const char* id;
    const char* what;
    const char* unit;
    double low, high;
    int origin; // CatalogueRow::origin
    const char* source;
};
struct Group {
    const char* title;
    std::vector<Reference> rows;
};

const std::vector<Group>& groups() {
    static const std::vector<Group> all{
        {"Кран 395, стенд (УР 20 л, ТМ 55 л, ГР 8,0)",
         {
             {"395.v", "V: ТМ с 5,0 до 4,0", "с", 4.0, 5.0, 1, "3508/р п. 8.3.28.6; ГОСТ 33724.1 табл. 4.4"},
             {"395.va", "VА: УР с 5,0 до 4,5", "с", 15.0, 20.0, 1, "3508/р п. 8.3.28.6"},
             {"395.vi", "VI: ТМ с 5,0 до 1,5", "с", 0.0, 3.0, 1, "3508/р п. 8.3.28.6; ГОСТ 33724.1 табл. 4.4"},
             {"395.ii.tm", "II с нуля: ТМ до 5,0", "с", 0.0, 4.0, 1, "3508/р п. 8.3.28.5"},
             {"395.ii.ur", "II с нуля: УР до 5,0", "с", 30.0, 40.0, 1, "3508/р п. 8.3.28.5"},
             {"395.ii.mr", "II с нуля: время УР при ГР 7,5 к времени при ГР 9,0", "", 0.9, 1.1, 3, "тестеры: темп УР не зависит от ГР; допуск наш"},
             {"395.i.ur", "I с нуля: УР до 5,0", "с", 25.0, 35.0, 3, "тестеры: 30 с"},
             {"395.peak", "II с нуля: ТМ на 20-й секунде", "атм", 7.0, 8.0, 2, "Крылов, рис. 99, с. 108: ≈0,75 МПа (снято с графика)"},
             {"395.stab", "сверхзарядка, утечка ТМ 2 мм: УР с 6,0 до 5,8", "с", 80.0, 120.0, 1, "3508/р п. 8.3.28.7; ГОСТ 33724.1 табл. 4.4"},
             {"395.stab.smooth", "то же: наибольшее изменение ТМ за 1 с", "атм", 0.0, 0.02, 1,
              "3508/р п. 8.3.28.7: «плавным без скачкообразного изменения»; число наше"},
             {"395.leak.ii", "II, утечка ТМ 2 мм: на сколько ТМ ниже УР", "атм", 0.0, 0.15, 1, "3508/р п. 8.3.28.4"},
             {"395.leak.iv", "IV, утечка ТМ 2 мм: на сколько ТМ ниже УР", "атм", 0.0, 0.15, 1, "3508/р п. 8.3.28.4"},
             {"395.hold", "II, утечка ТМ 1 мм: размах ТМ за 2 мин", "атм", 0.0, 0.2, 2, "Крылов, с. 98: точность ±0,1"},
             {"395.jerk.1", "то же: наибольшее изменение ТМ за 1 с", "атм", 0.0, 0.01, 3, "тестеры: без рывков; число наше"},
             {"395.jerk.2", "II, утечка ТМ 2 мм: наибольшее изменение ТМ за 1 с", "атм", 0.0, 0.01, 3, "тестеры: без рывков; число наше"},
             {"395.sens", "VА: на сколько упал УР, когда пошла разрядка ТМ", "атм", -0.05, 0.2, 1, "3508/р п. 8.3.28.8"},
             {"395.iii.leak", "III, утечка ТМ 2 мм: наименьшее падение ТМ за 10 с", "атм", 0.05, inf, 1,
              "3508/р п. 8.3.28.4: «должно непрерывно снижаться»; число наше"},
             {"395.iii.small", "III, утечка ТМ 1 мм: падение ТМ за минуту", "атм", 0.3, inf, 1, "3508/р п. 8.3.28.4; число наше"},
             {"395.iv.hold", "IV после ступени 0,5, утечка ТМ 2 мм: размах УР за 3 мин", "атм", 0.0, 0.2, 1, "3508/р п. 8.3.28.4: ±0,1"},
             {"395.iv.hold.tm", "то же: размах ТМ за 3 мин", "атм", 0.0, 0.2, 1, "ГОСТ 33724.1 табл. 4.4: ±0,1"},
             {"395.iv.rise", "IV после V на 1,5: завышение ТМ за 40 с", "атм", 0.0, 0.3, 1, "3508/р п. 8.3.28.10; Правила СНГ, прил. 5 п. 6"},
             {"395.ur.tight", "IV: падение УР за 3 мин", "атм", -0.01, 0.1, 1, "3508/р п. 8.3.28.9 (роста быть не должно)"},
             {"395.warm.step", "IV после ступени 0,5: отогрев УР за минуту", "атм", 0.04, 0.12, 2, "Крылов, с. 103: 0,05–0,1"},
             {"395.warm.full", "IV после V на 1,5: отогрев УР за минуту", "атм", 0.18, 0.32, 2, "Крылов, с. 103: 0,2–0,3"},
         }},
        {"Локомотив с краном 395 (кран, его ТМ, ГР)",
         {
             {"loco.flow.i", "I, открыт концевой кран: ГР 1000 л с 6,0 до 5,0", "с", 9.0, 12.0, 1,
              "Правила СНГ, прил. 5 п. 7; 3508/р п. 16.15.1 (≤12)"},
             {"loco.flow.ii", "II, открыт концевой кран: ГР 1000 л с 6,0 до 5,0", "с", 16.0, 20.0, 1,
              "Правила СНГ, прил. 5 п. 8; 3508/р п. 16.11.4 (≤20)"},
             {"loco.leak.ii", "II, утечка ТМ 5 мм: на сколько ниже встала ТМ", "атм", 0.0, 0.15, 1, "Правила СНГ, приёмка локомотива"},
             {"loco.leak.ur", "IV, утечка ТМ 5 мм: падение УР за 3 мин", "атм", -0.01, 0.1, 1, "Правила СНГ, приёмка локомотива"},
             {"loco.leak.stab", "сверхзарядка 1,3, утечка ТМ 5 мм: УР с 5,8 до 5,6", "с", 80.0, 120.0, 1, "Правила СНГ, приёмка локомотива"},
             {"loco.leak.iii", "III, утечка ТМ 5 мм: наименьшее падение ТМ и УР за секунду", "атм", 0.02, inf, 1,
              "Правила СНГ: «одновременное и непрерывное снижение»; число наше"},
             {"loco.open.iv", "IV после ступени, открыт концевой кран: падение УР за 30 с", "атм", -0.12, 0.15, 1, "Правила СНГ, приёмка локомотива"},
             {"loco.418.on", "грузовой локомотив, УР ниже на 0,3: 418 сработал", "", 1.0, 1.0, 1, "Правила СНГ, приёмка локомотива"},
             {"loco.418.off", "то же, УР ниже на 0,7: 418 погас", "", 0.0, 0.0, 1, "Правила СНГ, приёмка локомотива"},
         }},
        {"Зарядка и УР в поезде",
         {
             {"ur.charge", "локомотив один, II с нуля: УР до 4,95", "с", 30.0, 40.0, 1, "3508/р п. 8.3.28.5; тестеры: обычно 40"},
             {"ur.straight", "то же: время до 2,5 к времени до 4,95", "", 0.42, 0.58, 3, "тестеры: по прямой; Крылов, рис. 99"},
             {"hump.lone", "то же: на сколько горб ТМ не дошёл до ГР", "атм", -0.1, 0.8, 3, "тестеры: одиночный локомотив до давления ГР"},
             {"hump.zero", "8 пассажирских, II с нуля: горб ТМ над зарядным", "атм", 1.2, 2.3, 2, "тестеры по Асадченко: 0,15–0,20 МПа ±0,03"},
             {"hump.ahead", "то же: наименьшее опережение УР магистралью", "атм", 0.0, inf, 3, "тестеры: стрелка ТМ впереди УР"},
             {"ur.step", "8 пассажирских, II после ступени 0,8: УР до 4,95", "с", 3.0, 7.0, 3, "тестеры: ≈4 с; Крылов, рис. 99: 6–8"},
             {"hump.step", "то же: горб ТМ над зарядным", "атм", 0.5, 1.6, 2, "тестеры по Асадченко: 0,08–0,13 МПа ±0,03"},
             {"ur.full", "8 пассажирских, II после полного служебного: УР до 4,95", "с", 8.0, 16.0, 3, "тестеры: ≈12 с"},
             {"hump.full", "то же: горб ТМ над зарядным", "атм", 0.2, 1.3, 2, "тестеры по Асадченко: 0,05–0,10 МПа ±0,03"},
             {"hump.brakes", "то же: наибольший ТЦ через 30 с и позже", "атм", 0.0, 0.1, 2, "Асадченко: на спаде горба ВР не тормозят"},
             {"i.faster", "8 пассажирских с нуля: хвост до 4,5 в I к времени во II", "", 0.0, 1.0, 2, "тестеры: II не обгоняет I; Крылов, с. 99"},
             {"i.head", "то же: на сколько голова во II выше, чем в I", "атм", -inf, 0.1, 3, "тестеры: II не обгоняет I"},
             {"charge.tail", "ВЛ10 + 75 цистерн, состояние 6, II с нуля: хвост до 4,5", "с", 400.0, 1620.0, 2, "Крылов, с. 320: 300 осей заряжаются 27 мин"},
             {"charge.later", "то же: хвост позже головы", "раз", 1.2, inf, 3, "тестеры: хвост заряжается медленнее"},
             {"emu.charge", "МВПС, 10 вагонов, ТМ с нуля, II, зарядное 4,6: голова до 4,45", "с", 2.0, 6.0, 3, "тестеры: ≈4 с"},
             {"emu.main", "то же: просадка ГР (1020 л)", "атм", 0.4, 1.5, 3, "тестеры: около 1"},
         }},
        {"Ступени",
         {
             {"step.2te10", "2ТЭ10М + 19 пассажирских, ступени 0,5 / 1,0 / 1,5: вагонов в экстренном", "", 0.0, 0.0, 3,
              "тестеры: служебная ступень не становится экстренным"},
             {"step.fall", "то же, ступень 0,5: падение ТМ хвоста за 40 с", "атм", 0.4, 0.8, 3, "тестеры: ТМ падает на ступень (292 добавляет до 0,2–0,25)"},
             {"step.ep", "ЭПТ включён, во II открыт стоп-кран последнего вагона: ТЦ первого через 15 с", "атм", 3.0, inf, 3,
              "тестеры: при включённом ЭПТ разрядка ТМ тормозит; число наше"},
             {"step.first", "10 пассажирских, ступень 0,3: доля вагонов с ТЦ выше 0,3", "", 1.0, 1.0, 1, "Правила СНГ п. 50: первая ступень 0,03 МПа"},
             {"step.first.20", "то же, 20 вагонов", "", 1.0, 1.0, 1, "Правила СНГ п. 50: «независимо от длины состава»"},
             {"step.empty", "100 порожних, ступень 0,4: доля вагонов с ТЦ выше 0,3", "", 1.0, 1.0, 1, "Правила СНГ: первая ступень порожнего 0,04–0,06 МПа"},
             {"step.loaded", "100 гружёных, ступень 0,5: доля вагонов с ТЦ выше 0,3", "", 1.0, 1.0, 1, "Правила СНГ: первая ступень гружёного 0,05–0,08 МПа"},
             {"step.over", "20 пассажирских, ступень 0,6 на сверхзарядке 0,7, затем II: доля тормозящих после отпуска", "", -inf, inf, 3, "вопрос тестерам"},
         }},
        {"Отпуск",
         {
             {"release.tail", "100 гружёных, ступень 0,7, I до +0,6: хвост начал отпуск", "с", 17.0, 20.0, 3, "практика РЖД (тестеры)"},
             {"release.step", "то же: последний вагон ниже 0,4", "с", 0.0, 60.0, 1, "Правила СНГ, прил. 5 п. 9: 300–400 осей"},
             {"release.full", "100 гружёных, II после полного служебного: последний ниже 0,4", "с", 0.0, 90.0, 1, "ГОСТ 33724.1 табл. 4.3; Крылов, с. 156: 60"},
             {"release.pass", "15 пассажирских, ступень 0,6, I до зарядного: последний ниже 0,4", "с", 0.0, 25.0, 1, "Правила СНГ, прил. 5 п. 9: до 80 осей"},
         }},
        {"I и переход во II",
         {
             {"push.1.50", "толчок в I за 1 с, ТМ 50 м", "атм", 2.2, 3.3, 3, "расчёт тестеров: 0,270 МПа ±20 %"},
             {"push.1.100", "толчок в I за 1 с, ТМ 100 м", "атм", 1.16, 1.74, 3, "расчёт тестеров: 0,142 МПа ±20 %"},
             {"push.1.150", "толчок в I за 1 с, ТМ 150 м", "атм", 0.78, 1.16, 3, "расчёт тестеров: 0,095 МПа ±20 %"},
             {"push.1.200", "толчок в I за 1 с, ТМ 200 м", "атм", 0.68, 1.02, 3, "расчёт тестеров: 0,083 МПа ±20 %"},
             {"push.1.400", "толчок в I за 1 с, ТМ 400 м", "атм", 0.68, 1.02, 3, "расчёт тестеров: 0,083 МПа ±20 %"},
             {"push.2.100", "толчок в I за 2 с, ТМ 100 м", "атм", 2.2, 3.3, 3, "расчёт тестеров: 0,270 МПа ±20 %"},
             {"push.2.150", "толчок в I за 2 с, ТМ 150 м", "атм", 1.55, 2.32, 3, "расчёт тестеров: 0,190 МПа ±20 %"},
             {"push.2.200", "толчок в I за 2 с, ТМ 200 м", "атм", 1.16, 1.74, 3, "расчёт тестеров: 0,142 МПа ±20 %"},
             {"push.2.300", "толчок в I за 2 с, ТМ 300 м", "атм", 0.78, 1.16, 3, "расчёт тестеров: 0,095 МПа ±20 %"},
             {"push.2.400", "толчок в I за 2 с, ТМ 400 м", "атм", 0.68, 1.02, 3, "расчёт тестеров: 0,083 МПа ±20 %"},
             {"push.build", "ТМ 400 м: доля толчка за 1 с, набранная за полсекунды", "", 0.0, 0.75, 3, "тестеры: набирается за секунду"},
             {"push.length", "I 2 с: подъём у 7 пассажирских к подъёму у 60 полувагонов", "раз", 1.2, inf, 3, "тестеры: чем длиннее, тем медленнее"},
             {"push.ep2k", "ЭП2К + 14 пассажирских, I 2 с с 5,1: наибольшая ТМ", "атм", 5.7, 6.0, 3, "тестеры, живой поезд: 5,8–5,9"},
             {"push.ep2k.ur", "то же: УР", "атм", 5.2, 5.45, 3, "тестеры, живой поезд: 5,3–5,4"},
             {"push.ep2k.hold", "то же, I 5 с: ТМ", "атм", 5.7, 6.4, 3, "тестеры: дальше в I особо не растёт; допуск наш"},
             {"push.2te.1", "2ТЭ116 + 54 полувагона, I после ступени 0,7: подъём за 1 с", "атм", 0.85, 1.27, 3, "тестеры: +1,06 ±20 %"},
             {"push.2te.3", "то же: ТМ на 3-й секунде", "атм", 5.3, 5.9, 4, "нынешняя модель по тестерам: 5,60"},
             {"push.2te.6", "то же: ТМ на 6-й секунде", "атм", 6.0, 6.65, 4, "нынешняя модель по тестерам: 6,32"},
             {"push.2te.11", "то же: ТМ на 11-й секунде", "атм", 6.7, 7.4, 4, "нынешняя модель по тестерам: 7,06"},
             {"push.2te.fall", "то же, на 6-й секунде во II: падение ТМ до 5,6", "атм/с", 0.35, 0.9, 3, "тестеры: 0,4, затем 0,6 атм/с"},
             {"push.lead", "то же, I до УР 7,0: опережение УР магистралью", "атм", 0.0, 0.7, 3, "тестеры: сходит на нет, когда УР подходит к ГР"},
         }},
        {"Ликвидация сверхзарядки в поезде",
         {
             {"stab.train", "14 пассажирских, в I до УР 6,4, затем II: УР с 5,8 до 5,6", "с", 80.0, 120.0, 1, "Правила СНГ, приёмка локомотива"},
             {"stab.brakes", "то же: наибольший ТЦ", "атм", 0.0, 0.1, 1, "Правила СНГ: темп ниже мягкости ВР"},
         }},
        {"II, III, IV, утечки, состояние тормозов",
         {
             {"jerk.short", "ВЛ10 + 5 цистерн, состояние 6, II: наибольшее изменение ТМ головы за 1 с", "атм", 0.0, 0.01, 3,
              "тестеры: без рывков; число наше"},
             {"jerk.long", "ВЛ10 + 75 цистерн, состояние 6, II: наибольшее изменение ТМ головы за 1 с", "атм", 0.0, 0.01, 3,
              "тестеры: без рывков; число наше"},
             {"ur.leak.1", "состояние 1, IV: падение УР за 3 мин", "атм", 0.24, 0.36, 3, "тестеры: 0,3"},
             {"ur.leak.5", "состояние 5, IV: падение УР за 3 мин", "атм", 0.05, 0.105, 1, "3508/р п. 8.3.28.9: ≤0,1; тестеры: 0,1 при 5"},
             {"ur.leak.10", "состояние 10, IV: падение УР за 3 мин", "атм", -0.01, 0.02, 3, "тестеры: 0"},
             {"483.soft", "483: ТМ на 0,2 за 50 с, наибольший ТЦ", "атм", 0.0, 0.1, 2, "Крылов, с. 154"},
             {"483.soft.732", "483: ТМ с 6,0 до 5,7 за 55 с, наибольший ТЦ", "атм", 0.0, 0.1, 1, "732-ЦВ-ЦЛ п. 16.3: 50–60 с"},
             {"iii.fall.1", "ВЛ10 + 75 цистерн, состояние 1, III: ТМ головы за минуту", "атм", 0.25, 0.55, 4, "нынешняя модель: 0,39–0,40"},
             {"iii.fall.6", "то же, состояние 6", "атм", 0.1, 0.28, 4, "нынешняя модель: 0,19"},
             {"iii.fall.10", "то же, состояние 10", "атм", 0.0, 0.08, 4, "нынешняя модель: 0,05"},
             {"iii.brakes.6", "состояние 6, минута в III: наибольший ТЦ", "атм", 0.0, 0.1, 3, "тестеры: самоторможения быть не должно"},
             {"iii.brakes.10", "состояние 10, минута в III: наибольший ТЦ", "атм", 0.0, 0.1, 3, "тестеры: самоторможения быть не должно"},
             {"drop.300.1", "75 цистерн, состояние 1, II: ТМ голова–хвост", "атм", 0.33, 0.45, 3, "практика тестеров: 0,39–0,40"},
             {"drop.300.3", "то же, состояние 3", "атм", 0.23, 0.35, 3, "практика тестеров: 0,28–0,30"},
             {"drop.300.6", "то же, состояние 6", "атм", 0.09, 0.19, 3, "практика тестеров: 0,13–0,14"},
             {"drop.300.10", "то же, состояние 10", "атм", 0.0, 0.09, 3, "практика тестеров: 0,04"},
             {"drop.400.6", "100 цистерн, состояние 6, II: ТМ голова–хвост", "атм", 0.14, 0.26, 3, "практика тестеров: 0,18–0,20"},
         }},
        {"Экстренное, ЭПК, ускорители",
         {
             {"vi.ur", "VI: УР с 5,0 до 0,05", "с", 38.0, 47.0, 3, "тестеры: 40–45 с"},
             {"vi.straight", "VI: время УР до 2,5 к времени до 0,05", "", 0.4, 0.6, 3, "тестеры: по прямой"},
             {"vi.lone", "локомотив один, VI: ТМ с 5,0 до 1,0", "с", 0.0, 3.0, 3, "тестеры: проверка крана"},
             {"vi.half", "локомотив один, VI: ТМ с 5,0 до 2,5", "с", 0.0, 3.0, 1, "Правила СНГ, приёмка локомотива"},
             {"vi.emu", "МВПС, 8 вагонов, VI: ТМ головы с 5,0 до 1,0", "с", 0.0, 3.0, 3, "тестеры: не дольше 3 с"},
             {"vi.pass.5", "20 пассажирских, VI: ТМ первого вагона через 5 с", "атм", -inf, inf, 3, "вопрос тестерам: как у живого поезда"},
             {"vi.pass.20", "то же, через 20 с", "атм", -inf, inf, 3, "вопрос тестерам: как у живого поезда"},
             {"vi.front", "2ТЭ116 + 33 гружёных, VI 30 с, II до отпуска: экстренных вагонов через 60 с", "", 0.0, 0.0, 3, "тестеры: фронт не ходит повторно"},
             {"epk.ii", "ЭПК открыт, II: ТМ локомотива", "атм", 2.0, 2.5, 3, "тестеры: 2,0–2,5"},
             {"epk.i", "ЭПК открыт: ТМ в I минус ТМ во II", "атм", -0.5, 0.5, 3, "тестеры: I работает как II; допуск наш"},
             {"epk.iv", "ЭПК открыт: ТМ в IV минус ТМ во II", "атм", -inf, 0.1, 3, "тестеры: в IV не выше"},
             {"epk.close", "ЭПК на стенде: при какой ТМ срывной клапан сел", "атм", 1.3, 2.0, 2, "Крылов, с. 230, 307: 0,15 +0,05 −0,02 МПа"},
             {"epk.iii", "ЭПК открыт, III: ТМ через 2 мин", "атм", 0.0, 0.2, 3, "тестеры: уходит до нуля"},
             {"epk.v", "ЭПК открыт, V: ТМ через 2 мин", "атм", 0.0, 0.2, 3, "тестеры: уходит до нуля"},
             {"epk.vi", "ЭПК открыт, VI: ТМ через 2 мин", "атм", 0.0, 0.2, 3, "тестеры: уходит до нуля"},
             {"wave.483", "100 гружёных, VI: волна экстренного 483", "м/с", 275.0, 340.0, 1, "ГОСТ 33724.1 табл. 4.3: ≥275"},
             {"wave.292", "20 пассажирских, VI: волна экстренного 292", "м/с", 250.0, 340.0, 1, "ГОСТ 33724.1 табл. 4.1: ≥250"},
         }},
        {"Концевые краны и проверки",
         {
             {"cock.front", "2 секции, открыт кран задней, II: ТМ передней", "атм", 2.5, 3.8, 3, "тестеры: 2,5–3,8"},
             {"cock.rear", "то же: ТМ задней", "атм", 0.15, 1.5, 3, "тестеры: 0,15–1,5"},
             {"t07.fall", "Т07, 2 секции + 60 полувагонов, хвостовой кран 10 с: падение у головы", "атм", 0.1, 0.25, 3, "тестеры: 0,22–0,23; Осипов: 0,1–0,2"},
             {"t07.418", "то же: 418 локомотива сработал", "", 1.0, 1.0, 3, "тестеры: 418 загорается"},
             {"t07.share", "то же: доля вагонов в экстренном", "", 0.0, 0.95, 1, "808-2022 прил. К: проверка целостности, не экстренное поезда"},
             {"t07.back", "то же: через сколько после закрытия голова снова в 0,15 от УР", "с", 0.0, 60.0, 1, "808-2022 прил. К: давление восстанавливается; число наше"},
             {"blow.head", "15 пассажирских, хвостовой кран 10 с: сработало ускорителей в первой половине", "", 2.0, inf, 1, "808-2022 прил. К: не меньше 2"},
             {"blow.tail", "то же, во второй половине", "", 2.0, inf, 1, "808-2022 прил. К: не меньше 2"},
         }},
        {"ЭПТ",
         {
             {"ep.fill", "20 вагонов с ЭПТ, VЭ: ТЦ до 3,0", "с", 2.5, 4.0, 1, "3508/р п. 19.7.2.3: 2,5–3,5; ГОСТ 33724.4: 2,5–4"},
             {"ep.spread", "то же: разброс времени по вагонам", "%", 0.0, 10.0, 3, "тестеры: ±5 %"},
             {"ep.full", "то же: ТЦ через 10 с", "атм", 3.65, 3.98, 1, "Правила СНГ: 0,37–0,39 МПа"},
             {"ep.hold", "то же, торможение держат 400 с: ТЦ", "атм", 3.65, 3.98, 3, "тестеры: не выше полного служебного"},
             {"ep.release.000", "305-000: отпуск ТЦ с 3,8 до 0,4", "с", 3.5, 5.5, 1, "732-ЦВ-ЦЛ п. 39.2; ГОСТ 33724.4; Крылов, с. 194: 8–10"},
             {"ep.release.001", "305-001: отпуск ТЦ с 3,8 до 0,4", "с", 3.5, 4.5, 1, "3508/р п. 19.7.2.3; Крылов, с. 194"},
         }},
        {"Авторежим 265А-1 (старым 483)",
         {
             {"auto.empty", "порожний, полное служебное: ТЦ", "атм", 1.22, 1.63, 1, "732-ЦВ-ЦЛ табл. 10: 0,12–0,16 МПа"},
             {"auto.half", "загрузка 50 %, полное служебное: ТЦ", "атм", 2.75, 3.15, 3, "тестеры: 0,29 МПа"},
             {"auto.full", "гружёный, полное служебное: ТЦ", "атм", 3.06, 3.47, 1, "732-ЦВ-ЦЛ табл. 11: 0,30–0,34 МПа"},
         }},
    };
    return all;
}

// What the pneumatics of parts does not come to yet: the furthest its value
// may stand from the tolerance (`at`, never: it may not come at all) and
// why. Only taken off, or an `at` moved nearer; a new one needs its reason
// written here and in docs/pneumatics.md.
struct Known {
    const char* id;
    double at;
    const char* why;
};
const std::vector<Known>& known_differences() {
    static const std::vector<Known> all{
        {"395.ii.mr", 1.208, "УР наполняется из УК, а УК стоит тем выше, чем выше ГР"},
        {"emu.charge", 11.3, "по норме проходимости во II столько воздуха быстрее не проходит"},
        {"step.first.20", 0.8, "ТМ хвоста проваливается глубже ступени и возвращается: начав тормозить, вагоны отпускают"},
        {"release.tail", 15.55, "отпуск доходит до хвоста раньше, чем у тестеров; причина не найдена"},
        {"push.1.50", 1.859, "расчёт тестеров берёт подачу постоянной, а она падает, когда ТМ подходит к ГР"},
        {"push.1.100", 1.157, "расчёт тестеров берёт подачу постоянной, а она падает, когда ТМ подходит к ГР"},
        {"push.2.100", 1.732, "расчёт тестеров берёт подачу постоянной, а она падает, когда ТМ подходит к ГР"},
        {"push.2.150", 1.353, "расчёт тестеров берёт подачу постоянной, а она падает, когда ТМ подходит к ГР"},
        {"push.2.400", 1.075, "голову длинной ТМ держит её трение, в расчёте тестеров его нет"},
        {"push.build", 0.831, "волна поднимает голову сразу, дальше её держит трение ТМ"},
        {"push.length", 1.099, "волна от хвоста короткого поезда возвращается за секунду, но добавляет меньше"},
        {"push.ep2k", 6.505, "путь воздуха взят по нормам крана 395; какой он у ЭП2К, спрашиваем"},
        {"push.ep2k.hold", 6.868, "то же"},
        {"push.2te.3", 6.199, "подача падает, когда ТМ подходит к ГР; у нынешней модели она почти ровная"},
        {"push.2te.11", 6.506, "то же"},
        {"push.2te.fall", 1.673, "без I голова сразу теряет подпор, и реле открывает выпуск"},
        {"push.lead", -0.2052, "длинный поезд берёт всё, что пропускает путь: УР обгоняет ТМ"},
        {"vi.straight", 0.2162, "УР выпускает отверстие: чем ниже давление, тем медленнее"},
        {"epk.ii", 1.638, "по книге срывной клапан держит ТМ около своих 1,5"},
        {"epk.iii", 1.413, "по книге срывной клапан садится при 1,5, дальше выпускают 0,8 мм"},
        {"wave.483", 254.4, "волна медленнее нормы; причина не найдена"},
        {"wave.292", 227.4, "волна медленнее нормы; причина не найдена"},
        {"cock.front", 0.7682, "открытый кран выпускает больше, чем 395 подаёт по норме проходимости"},
        {"t07.fall", 0.3053, "в пути от крана до ТМ теряется давление; где стоит манометр, спрашиваем"},
        {"ep.release.000", 9.35, "305-000 учебника отпускает за 8–10 с, норма — нынешних 305"},
    };
    return all;
}

// ---- running ------------------------------------------------------------------------

using Results = std::map<std::string, double, std::less<>>;

// The largest change of a pressure within a second, from its values a tick
// apart: a jerk, not a drift.
class Jerk {
public:
    void operator()(const double value) {
        second_.push_back(value);
        if (second_.size() > static_cast<std::size_t>(std::lround(1.0 / tick)) + 1) second_.pop_front();
        most_ = (std::max)(most_, std::abs(second_.back() - second_.front()));
    }
    [[nodiscard]] double most() const { return most_; }

private:
    std::deque<double> second_;
    double most_ = 0.0;
};

// The driver's valve on the norms' stand.
struct Stand395 {
    pn::Network net;
    pn::NodeId main{}, air{}, pipe{};
    pn::DriverValve395 valve;
    pn::LinkId leak{};
    double time = 0.0;

    struct Setup {
        double ur = 5.2, tm = 5.2;
        pn::Handle395 position = pn::Handle395::running;
        double charging = 5.2; // the feed valve's setting
        double main = 8.0;
        double leak = 0.0; // mm, a hole in the brake pipe
    };
    explicit Stand395(const Setup& setup) {
        auto def = simulation::device_data()->valve395;
        def.charging = setup.charging;
        main = net.add_atmosphere(pn::from_kgf(setup.main));
        air = net.add_atmosphere();
        pipe = net.add_volume(55.0 * pn::litre, pn::from_kgf(setup.tm));
        valve = pn::add_driver_valve_395(net, main, pipe, air, def, pn::from_kgf(setup.ur), setup.position);
        leak = net.add_orifice(pipe, air, pn::OrificeDef::bore((std::max)(setup.leak, 0.1) * pn::millimetre, 0.7), setup.leak > 0.0 ? 1.0 : 0.0);
    }
    void handle(const pn::Handle395 position) { pn::set_handle(net, valve, position); }
    [[nodiscard]] double ur() const { return pn::to_kgf(net.pressure(valve.reservoir)); }
    [[nodiscard]] double tm() const { return pn::to_kgf(net.pressure(pipe)); }
    void step() {
        net.advance(tick);
        time += tick;
    }
    void run(const double seconds, const std::function<void()>& each = {}) {
        for (int i = static_cast<int>(std::lround(seconds / tick)); i > 0; --i) {
            step();
            if (each) each();
        }
    }
    double until(const std::function<bool()>& done, const double limit) {
        const double start = time;
        while (time - start < limit - 1e-9) {
            step();
            if (done()) return time - start;
        }
        return never;
    }
};

// A train of synthetic stock on a level track, standing, its keyboard
// driver's 395 on the first engine.
struct Consist {
    std::vector<EngineStock> engines;
    WagonStock wagon;
    std::size_t wagons = 0;
};
class Rig {
public:
    Rig(const Consist& consist, const bool realistic, const int condition = 0, const bool auto_mode = false) {
        std::vector<simulation::CarSetup> cars;
        double length = 0.0;
        for (const auto& e : consist.engines) {
            cars.push_back({.definition = &stock_.emplace_back(engine_definition(e))});
            length += e.length;
        }
        if (consist.wagons > 0) {
            const auto* wagon = &stock_.emplace_back(wagon_definition(consist.wagon));
            for (std::size_t i = 0; i < consist.wagons; ++i) cars.push_back({.definition = wagon});
            length += consist.wagon.length * static_cast<double>(consist.wagons);
        }
        engines_ = consist.engines.size();
        network_ = simulation::straight_test_track(length + 400.0);
        simulation::TrainSettings settings;
        settings.brake_model = simulation::BrakeModel::realistic;
        settings.physical_air = !realistic;
        settings.freight_auto_mode = auto_mode;
        train_ = std::make_unique<simulation::Train>(cars, settings);
        std::string error;
        if (!train_->place(*network_, 1, length + 200.0, true, &error)) throw std::runtime_error("the train is not placed: " + error);
        driver_ = simulation::attach_keyboard_driver(*train_);
        if (!driver_) throw std::runtime_error("no keyboard driver");
        if (condition > 0) train_->set_brake_condition(condition, 1);
    }

    [[nodiscard]] simulation::Train& train() { return *train_; }
    [[nodiscard]] simulation::DriverHandles& driver() { return *driver_; }
    [[nodiscard]] const std::shared_ptr<simulation::DriverHandles>& handles() const { return driver_; }
    [[nodiscard]] std::size_t engines() const { return engines_; }
    [[nodiscard]] std::size_t size() const { return train_->cars().size(); }
    [[nodiscard]] double time() const { return time_; }
    [[nodiscard]] double pipe(const std::size_t car) const { return train_->cars()[car].pipe; }
    [[nodiscard]] double cylinder(const std::size_t car) const { return train_->cars()[car].cylinder; }
    [[nodiscard]] double main() const { return train_->cars()[0].main_reservoir; }
    [[nodiscard]] double ur() const { return driver_->equalising; }
    [[nodiscard]] double head() const { return pipe(0); }
    [[nodiscard]] double tail() const { return pipe(size() - 1); }
    // The cars' (not the engines') cylinders.
    [[nodiscard]] double highest_cylinder() const {
        double top = 0.0;
        for (std::size_t i = engines_; i < size(); ++i) top = (std::max)(top, cylinder(i));
        return top;
    }
    // The cars whose cylinder stands over `level`, of all.
    [[nodiscard]] double share_over(const double level) const {
        std::size_t count = 0;
        for (std::size_t i = engines_; i < size(); ++i) count += cylinder(i) > level ? 1 : 0;
        return static_cast<double>(count) / static_cast<double>((std::max)(size() - engines_, std::size_t{1}));
    }

    void handle(const Handle position) { driver_->brake = position; }
    // Every car's air: the pipe and what is charged from it at `pressure`,
    // the engines' main reservoirs at `main`, the УР at `pressure`, II
    // charging to `charging`.
    void air(const double pressure, const double main, const double charging) {
        const auto p = static_cast<float>(pressure);
        for (std::size_t i = 0; i < size(); ++i) {
            const bool engine = i < engines_;
            train_->set_air(i, {.pipe = p, .charging_pipe = 0.0f, .cylinder = 0.0f, .auxiliary = p, .control = p,
                                .main_reservoir = engine ? static_cast<float>(main) : 0.0f});
        }
        driver_->charging_pressure = static_cast<float>(charging);
        driver_->equalising = p;
        handle(Handle::running);
    }
    void charged(const double pressure = 5.0, const double main = 8.7) { air(pressure, main, pressure); }
    void step() {
        train_->step();
        time_ += tick;
    }
    void run(const double seconds, const std::function<void()>& each = {}) {
        for (int i = static_cast<int>(std::lround(seconds / tick)); i > 0; --i) {
            step();
            if (each) each();
        }
    }
    // Seconds until `done`; never past `limit`.
    double until(const std::function<bool()>& done, const double limit) {
        const double start = time_;
        while (time_ - start < limit - 1e-9) {
            step();
            if (done()) return time_ - start;
        }
        return never;
    }
    // V until the УР is `drop` below where it stood, then `after`.
    void brake(const double drop, const Handle after) {
        const double from = ur();
        handle(Handle::service);
        (void)until([&] { return ur() <= from - drop; }, 60.0);
        handle(after);
    }
    void end_cock(const std::size_t car, const bool open) {
        train_->set_car_flags(car, simulation::Train::CarFlags::pipe_ends, simulation::pipe_cock_rear, !open);
    }

private:
    std::deque<formats::WagonDefinition> stock_;
    std::unique_ptr<simulation::TrackNetwork> network_;
    std::unique_ptr<simulation::Train> train_;
    std::shared_ptr<simulation::DriverHandles> driver_;
    std::size_t engines_ = 0;
    double time_ = 0.0;
};

// The ЭПК's exhaust open while `open`, the driver's valve working on.
class EpkModule final : public simulation::CarModule {
public:
    EpkModule(std::shared_ptr<simulation::DriverHandles> handles, std::shared_ptr<bool> open) : keyboard_(std::move(handles), true), open_(std::move(open)) {}
    [[nodiscard]] std::string_view name() const override { return "epk"; }
    void step(const double dt, const simulation::EngineInputs& inputs, simulation::EngineDemands& demands) override {
        keyboard_.step(dt, inputs, demands);
        demands.epk_vent = *open_;
    }

private:
    simulation::KeyboardController keyboard_;
    std::shared_ptr<bool> open_;
};

// The stock of the testers' cases, by the books' or their files' figures.
const EngineStock passenger_engine{.mass = 135.0, .length = 21.7, .main_reservoir = 1000.0};                                        // an ЭП2К
const EngineStock vl10_section{.mass = 92.0, .length = 16.4, .main_reservoir = 750.0, .distributor = formats::BrakeDistributor::vr483};
const EngineStock diesel_section{.mass = 138.0, .length = 18.15, .main_reservoir = 1000.0, .distributor = formats::BrakeDistributor::vr483}; // a 2ТЭ116's
const WagonStock gondola{.freight = true, .mass = 94.0, .length = 13.92};
const WagonStock tank{.freight = true, .mass = 90.0, .length = 12.02};
const WagonStock coach{.freight = false, .mass = 58.0, .length = 24.5};

EngineStock with_ep(EngineStock engine) {
    engine.ep = true;
    return engine;
}
WagonStock with_ep(WagonStock wagon, const formats::BrakeDistributor distributor = formats::BrakeDistributor::evr305) {
    wagon.ep = true;
    wagon.distributor = distributor;
    return wagon;
}

// ---- the runs -------------------------------------------------------------------------

void stand_service(const bool, Results& out) {
    using P = pn::Handle395;
    {
        Stand395 s({});
        s.run(30.0);
        s.handle(P::service);
        (void)s.until([&] { return s.tm() <= 5.0; }, 30.0);
        out["395.v"] = s.until([&] { return s.tm() <= 4.0; }, 30.0);
    }
    {
        Stand395 s({});
        s.run(30.0);
        s.handle(P::slow_service);
        (void)s.until([&] { return s.ur() <= 5.0; }, 60.0);
        out["395.va"] = s.until([&] { return s.ur() <= 4.5; }, 60.0);
    }
    {
        // The УР's fall when the brake pipe has followed by 0.05.
        Stand395 s({});
        s.run(30.0);
        const double ur = s.ur(), tm = s.tm();
        s.handle(P::slow_service);
        (void)s.until([&] { return s.tm() <= tm - 0.05; }, 60.0);
        out["395.sens"] = ur - s.ur() - 0.05;
    }
    {
        Stand395 s({});
        s.run(30.0);
        s.handle(P::emergency);
        (void)s.until([&] { return s.tm() <= 5.0; }, 30.0);
        out["395.vi"] = s.until([&] { return s.tm() <= 1.5; }, 30.0);
    }
}

void stand_charge(const bool, Results& out) {
    using P = pn::Handle395;
    const auto time_of_ur = [](Stand395& s) { return s.until([&] { return s.ur() >= 5.0; }, 120.0); };
    {
        Stand395 s({.ur = 0.0, .tm = 0.0});
        double tm = never, peak = never;
        const double ur = s.until(
            [&] {
                if (std::isnan(tm) && s.tm() >= 5.0) tm = s.time;
                if (std::isnan(peak) && s.time >= 20.0) peak = s.tm();
                return s.ur() >= 5.0;
            },
            120.0);
        out["395.ii.tm"] = tm;
        out["395.ii.ur"] = ur;
        out["395.peak"] = peak;
    }
    Stand395 low({.ur = 0.0, .tm = 0.0, .main = 7.5});
    Stand395 high({.ur = 0.0, .tm = 0.0, .main = 9.0});
    out["395.ii.mr"] = time_of_ur(low) / time_of_ur(high);
    Stand395 release({.ur = 0.0, .tm = 0.0, .position = P::release});
    out["395.i.ur"] = time_of_ur(release);
}

void stand_overcharge(const bool, Results& out) {
    Stand395 s({.ur = 6.4, .tm = 6.4, .charging = 5.0, .leak = 2.0});
    (void)s.until([&] { return s.ur() <= 6.0; }, 600.0);
    // From 6.0 to 5.3.
    Jerk jerk;
    const auto watch = [&] { jerk(s.tm()); };
    out["395.stab"] = s.until(
        [&] {
            watch();
            return s.ur() <= 5.8;
        },
        600.0);
    (void)s.until(
        [&] {
            watch();
            return s.ur() <= 5.3;
        },
        600.0);
    out["395.stab.smooth"] = jerk.most();
}

void stand_leaks(const bool, Results& out) {
    using P = pn::Handle395;
    for (const auto position : {P::running, P::lap_feed}) {
        Stand395 s({.position = position, .leak = 2.0});
        double low = 0.0;
        s.run(120.0, [&] { low = (std::max)(low, s.ur() - s.tm()); });
        out[position == P::running ? "395.leak.ii" : "395.leak.iv"] = low;
    }
    for (const double leak : {1.0, 2.0}) {
        Stand395 s({.leak = leak});
        s.run(60.0);
        double low = 100.0, high = 0.0;
        Jerk jerk;
        s.run(120.0, [&] {
            low = (std::min)(low, s.tm());
            high = (std::max)(high, s.tm());
            jerk(s.tm());
        });
        if (leak < 1.5) out["395.hold"] = high - low;
        out[leak < 1.5 ? "395.jerk.1" : "395.jerk.2"] = jerk.most();
    }
    {
        Stand395 s({.leak = 2.0});
        s.run(30.0);
        s.handle(P::lap);
        double least = 100.0;
        for (int k = 0; k < 6; ++k) {
            const double from = s.tm();
            s.run(10.0);
            least = (std::min)(least, from - s.tm());
        }
        out["395.iii.leak"] = least;
    }
    {
        Stand395 s({.leak = 1.0});
        s.run(30.0);
        s.handle(P::lap);
        const double from = s.tm();
        s.run(60.0);
        out["395.iii.small"] = from - s.tm();
    }
}

void stand_lap(const bool, Results& out) {
    using P = pn::Handle395;
    const auto down = [](Stand395& s, const double drop) {
        s.run(30.0);
        const double from = s.ur();
        s.handle(P::service);
        (void)s.until([&] { return s.ur() <= from - drop; }, 30.0);
        s.handle(P::lap_feed);
    };
    {
        // The step's own settling (the УР warming, the pipe coming down to
        // it) left out: the first 60 s.
        Stand395 s({.leak = 2.0});
        down(s, 0.5);
        s.run(60.0);
        double ur_low = 100.0, ur_high = 0.0, tm_low = 100.0, tm_high = 0.0;
        s.run(180.0, [&] {
            ur_low = (std::min)(ur_low, s.ur()), ur_high = (std::max)(ur_high, s.ur());
            tm_low = (std::min)(tm_low, s.tm()), tm_high = (std::max)(tm_high, s.tm());
        });
        out["395.iv.hold"] = ur_high - ur_low;
        out["395.iv.hold.tm"] = tm_high - tm_low;
    }
    {
        Stand395 s({});
        down(s, 0.5);
        const double from = s.ur();
        s.run(60.0);
        out["395.warm.step"] = s.ur() - from;
    }
    {
        Stand395 s({});
        down(s, 1.5);
        const double from = s.ur();
        double low = s.tm(), rise = 0.0;
        s.run(40.0, [&] {
            low = (std::min)(low, s.tm());
            rise = (std::max)(rise, s.tm() - low);
        });
        out["395.iv.rise"] = rise;
        s.run(20.0);
        out["395.warm.full"] = s.ur() - from;
    }
    {
        Stand395 s({});
        s.run(30.0);
        s.handle(P::lap_feed);
        const double from = s.ur();
        s.run(180.0);
        out["395.ur.tight"] = from - s.ur();
    }
}

// A locomotive: its main reservoirs (`main_volume` m³; 0: held at 8.5), the
// valve, its brake pipe with a leak and the end cock on the cab's side.
struct Locomotive {
    pn::Network net;
    pn::NodeId main{}, air{};
    pn::Car car;
    pn::DriverValve395 valve;
    pn::LinkId leak{}, end{};
    double time = 0.0;

    Locomotive(const double pressure, const double charging, const double main_volume = 0.0) {
        const auto devices = simulation::device_data();
        air = net.add_atmosphere();
        main = main_volume > 0.0 ? net.add_volume(main_volume, pn::from_kgf(8.0)) : net.add_atmosphere(pn::from_kgf(8.5));
        pn::CarDef def = devices->car;
        def.length = 16.4;
        def.distributor = false;
        car = pn::add_car(net, air, def, pn::CarPressures::charged(pn::from_kgf(pressure)));
        auto valve_def = devices->valve395;
        valve_def.charging = charging;
        const auto way = pn::add_valve_way(net, main, car.tee(), devices->parts.valve_way);
        valve = pn::add_driver_valve_395(net, way.main, way.pipe, air, valve_def, pn::from_kgf(pressure));
        leak = net.add_orifice(car.tee(), air, pn::OrificeDef::bore(5.0 * pn::millimetre, 0.7), 0.0);
        end = pn::open_end(net, car, false, air);
        net.set_opening(end, 0.0);
    }
    [[nodiscard]] double ur() const { return pn::to_kgf(net.pressure(valve.reservoir)); }
    [[nodiscard]] double tm() const { return pn::to_kgf(net.pressure(car.tee())); }
    [[nodiscard]] double gr() const { return pn::to_kgf(net.pressure(main)); }
    void run(const double seconds, const std::function<void()>& each = {}) {
        for (int i = static_cast<int>(std::lround(seconds / tick)); i > 0; --i) {
            net.advance(tick);
            time += tick;
            if (each) each();
        }
    }
    double until(const std::function<bool()>& done, const double limit) {
        const double start = time;
        while (time - start < limit - 1e-9) {
            net.advance(tick);
            time += tick;
            if (done()) return time - start;
        }
        return never;
    }
};

void stand_locomotive(const bool, Results& out) {
    using P = pn::Handle395;
    for (const bool release : {true, false}) {
        // Its main reservoirs of 1000 l from 8, the compressors off.
        Locomotive l(5.2, 5.2, 1000.0 * pn::litre);
        pn::set_handle(l.net, l.valve, release ? P::release : P::running);
        l.net.set_opening(l.end, 1.0);
        (void)l.until([&] { return l.gr() <= 6.0; }, 200.0);
        out[release ? "loco.flow.i" : "loco.flow.ii"] = l.until([&] { return l.gr() <= 5.0; }, 200.0);
    }
    {
        Locomotive l(5.0, 5.0);
        l.run(60.0);
        const double from = l.tm();
        l.net.set_opening(l.leak, 1.0);
        l.run(60.0);
        out["loco.leak.ii"] = from - l.tm();
    }
    {
        Locomotive l(5.0, 5.0);
        l.run(60.0);
        pn::set_handle(l.net, l.valve, P::lap_feed);
        l.net.set_opening(l.leak, 1.0);
        const double from = l.ur();
        l.run(180.0);
        out["loco.leak.ur"] = from - l.ur();
    }
    {
        Locomotive l(6.4, 5.1);
        l.net.set_opening(l.leak, 1.0);
        (void)l.until([&] { return l.ur() <= 5.8; }, 900.0);
        out["loco.leak.stab"] = l.until([&] { return l.ur() <= 5.6; }, 400.0);
    }
    {
        // Till the pipe is under 1.
        Locomotive l(5.0, 5.0);
        l.run(60.0);
        pn::set_handle(l.net, l.valve, P::lap);
        l.net.set_opening(l.leak, 1.0);
        l.run(0.5);
        double least = 100.0;
        while (l.tm() > 1.0 && l.time < 200.0) {
            const double tm = l.tm(), ur = l.ur();
            l.run(1.0);
            least = (std::min)({least, tm - l.tm(), ur - l.ur()});
        }
        out["loco.leak.iii"] = least;
    }
    {
        Locomotive l(5.0, 5.0);
        l.run(30.0);
        pn::set_handle(l.net, l.valve, P::service);
        const double from = l.ur();
        (void)l.until([&] { return l.ur() <= from - 0.6; }, 30.0);
        pn::set_handle(l.net, l.valve, P::lap_feed);
        l.run(10.0);
        l.net.set_opening(l.end, 1.0);
        const double at = l.ur();
        l.run(30.0);
        out["loco.open.iv"] = at - l.ur();
    }
}

// The 418 of a freight locomotive by the УР's step.
void sensor_418(const bool realistic, Results& out) {
    Rig rig({.engines = {diesel_section}}, realistic);
    rig.charged(5.0);
    rig.run(30.0);
    const double from = rig.ur();
    bool lit = false;
    const auto watch = [&] { lit = lit || rig.train().cars()[0].sensor418; };
    rig.handle(Handle::service);
    (void)rig.until(
        [&] {
            watch();
            return rig.ur() <= from - 0.3;
        },
        30.0);
    rig.handle(Handle::lap_feed);
    rig.run(5.0, watch);
    out["loco.418.on"] = lit ? 1.0 : 0.0;
    rig.handle(Handle::service);
    (void)rig.until([&] { return rig.ur() <= from - 0.7; }, 30.0);
    rig.handle(Handle::lap_feed);
    rig.run(20.0);
    out["loco.418.off"] = rig.train().cars()[0].sensor418 ? 1.0 : 0.0;
}

void lone_engine(const bool realistic, Results& out) {
    {
        Rig rig({.engines = {passenger_engine}}, realistic);
        rig.air(0.0, 9.0, 5.0);
        double half = never, peak = -10.0;
        out["ur.charge"] = rig.until(
            [&] {
                if (std::isnan(half) && rig.ur() >= 2.5) half = rig.time();
                peak = (std::max)(peak, rig.head() - rig.main());
                return rig.ur() >= 4.95;
            },
            120.0);
        out["ur.straight"] = half / out["ur.charge"];
        out["hump.lone"] = -peak;
    }
    {
        Rig rig({.engines = {passenger_engine}}, realistic);
        rig.charged(5.1);
        rig.run(20.0);
        rig.handle(Handle::emergency);
        double from = never, one = never, two = never, half = never, empty = never, ur_from = never;
        rig.run(60.0, [&] {
            const double t = rig.time();
            if (std::isnan(from) && rig.head() <= 5.0) from = t;
            if (std::isnan(two) && rig.head() <= 2.5) two = t - from;
            if (std::isnan(one) && rig.head() <= 1.0) one = t - from;
            if (std::isnan(ur_from) && rig.ur() <= 5.0) ur_from = t;
            if (std::isnan(half) && rig.ur() <= 2.5) half = t - ur_from;
            if (std::isnan(empty) && rig.ur() <= 0.05) empty = t - ur_from;
        });
        out["vi.half"] = two;
        out["vi.lone"] = one;
        out["vi.ur"] = empty;
        out["vi.straight"] = half / empty;
    }
}

void short_train(const bool realistic, Results& out) {
    const Consist eight{.engines = {passenger_engine}, .wagon = coach, .wagons = 8};
    {
        Rig rig(eight, realistic);
        rig.air(0.0, 9.0, 5.0);
        double peak = 0.0, ahead = 100.0;
        const double start = rig.time();
        (void)rig.until(
            [&] {
                peak = (std::max)(peak, rig.head());
                if (rig.time() - start > 5.0) ahead = (std::min)(ahead, rig.head() - rig.ur());
                return rig.ur() >= 4.8;
            },
            120.0);
        out["hump.zero"] = peak - 5.0;
        out["hump.ahead"] = ahead;
    }
    Rig rig(eight, realistic);
    rig.charged(5.0);
    rig.run(30.0);
    const auto release = [&](const char* ur, const char* hump) {
        rig.handle(Handle::running);
        const double start = rig.time();
        double peak = 0.0, back = never;
        rig.run(30.0, [&] {
            peak = (std::max)(peak, rig.head());
            if (std::isnan(back) && rig.ur() >= 4.95) back = rig.time() - start;
        });
        out[ur] = back;
        out[hump] = peak - 5.0;
    };
    rig.brake(0.8, Handle::lap_feed);
    rig.run(15.0);
    release("ur.step", "hump.step");
    rig.run(120.0);
    rig.brake(1.6, Handle::lap_feed);
    rig.run(30.0);
    release("ur.full", "hump.full");
    double top = 0.0;
    rig.run(60.0, [&] { top = (std::max)(top, rig.highest_cylinder()); });
    out["hump.brakes"] = top;
}

void empty_i_ii(const bool realistic, Results& out) {
    std::array<double, 2> tail{never, never};
    std::array<std::vector<double>, 2> head;
    for (const int k : {0, 1}) {
        Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 8}, realistic);
        rig.air(0.0, 9.0, 5.0);
        rig.handle(k == 0 ? Handle::charge : Handle::running);
        rig.run(30.0, [&] {
            if (std::isnan(tail[k]) && rig.tail() >= 4.5) tail[k] = rig.time();
            head[k].push_back(rig.head());
        });
    }
    out["i.faster"] = tail[0] / tail[1];
    double over = -100.0;
    for (std::size_t i = 0; i < head[0].size(); ++i) over = (std::max)(over, head[1][i] - head[0][i]);
    out["i.head"] = over;
}

void long_charge(const bool realistic, Results& out) {
    Rig rig({.engines = {vl10_section, vl10_section}, .wagon = tank, .wagons = 75}, realistic, 6);
    rig.air(0.0, 9.0, 5.0);
    double head = never;
    out["charge.tail"] = rig.until(
        [&] {
            if (std::isnan(head) && rig.head() >= 4.5) head = rig.time();
            return rig.tail() >= 4.5;
        },
        1700.0);
    out["charge.later"] = out["charge.tail"] / head;
}

// A multiple unit: its main reservoirs' 1020 l (Крылов, table 17) as its
// head car's; the pipe emptied by an emergency, the ЗР still charged.
void multiple_unit(const bool realistic, Results& out) {
    using D = formats::BrakeDistributor;
    const EngineStock head{.mass = 45.0, .length = 21.5, .main_reservoir = 1020.0, .ep = true, .distributor = D::evr305_001};
    const WagonStock car = with_ep(WagonStock{.freight = false, .mass = 55.0, .length = 21.5}, D::evr305_001);
    {
        Rig rig({.engines = {head}, .wagon = car, .wagons = 9}, realistic);
        rig.charged(4.6, 8.0);
        rig.run(10.0);
        rig.handle(Handle::emergency);
        rig.run(60.0);
        const double from = rig.main();
        rig.handle(Handle::running);
        double low = from;
        out["emu.charge"] = rig.until(
            [&] {
                low = (std::min)(low, rig.main());
                return rig.head() >= 4.45;
            },
            60.0);
        rig.run(20.0, [&] { low = (std::min)(low, rig.main()); });
        out["emu.main"] = from - low;
    }
    {
        Rig rig({.engines = {head}, .wagon = car, .wagons = 7}, realistic);
        rig.charged(5.1, 8.0);
        rig.run(20.0);
        rig.handle(Handle::emergency);
        double from = never;
        double one = never;
        rig.run(20.0, [&] {
            if (std::isnan(from) && rig.head() <= 5.0) from = rig.time();
            if (std::isnan(one) && rig.head() <= 1.0) one = rig.time() - from;
        });
        out["vi.emu"] = one;
    }
    {
        // The 305-001's release (the cars').
        Rig rig({.engines = {head}, .wagon = car, .wagons = 3}, realistic);
        rig.charged(5.0, 8.0);
        rig.run(10.0);
        rig.driver().ep_brake = true;
        rig.handle(Handle::ep_service);
        rig.run(10.0);
        rig.handle(Handle::running);
        double from = never;
        const double all = rig.until(
            [&] {
                if (std::isnan(from) && rig.cylinder(1) <= 3.8) from = rig.time();
                return rig.cylinder(1) <= 0.4;
            },
            40.0);
        out["ep.release.001"] = std::isnan(all) ? never : rig.time() - from;
    }
}

void steps(const bool realistic, Results& out) {
    {
        double emergency = 0.0;
        for (const double drop : {0.5, 1.0, 1.5}) {
            Rig rig({.engines = {diesel_section, diesel_section}, .wagon = {.freight = false, .mass = 64.0, .length = 24.5}, .wagons = 19}, realistic);
            rig.charged(5.2);
            rig.run(30.0);
            const double tail = rig.tail();
            rig.brake(drop, Handle::lap_feed);
            rig.run(40.0, [&] { emergency = (std::max)(emergency, static_cast<double>(rig.train().emergency_cars())); });
            if (drop < 0.6) out["step.fall"] = tail - rig.tail();
        }
        out["step.2te10"] = emergency;
    }
    {
        Rig rig({.engines = {with_ep(passenger_engine)}, .wagon = with_ep(coach), .wagons = 10}, realistic);
        rig.charged(5.0);
        rig.run(20.0);
        rig.driver().ep_brake = true;
        rig.train().set_car_flags(rig.size() - 1, simulation::Train::CarFlags::valves, simulation::valve_emergency, true);
        rig.run(15.0);
        out["step.ep"] = rig.cylinder(1);
    }
    {
        // A step from an overcharge (docs/pneumatics.md, "Open questions").
        Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 20}, realistic);
        rig.charged(5.0);
        rig.run(20.0);
        rig.brake(1.5, Handle::lap_feed);
        rig.run(30.0);
        rig.handle(Handle::charge);
        (void)rig.until([&] { return rig.ur() >= 5.7; }, 30.0);
        rig.handle(Handle::running);
        rig.run(60.0);
        rig.brake(0.6, Handle::lap_feed);
        rig.run(120.0);
        rig.handle(Handle::running);
        rig.run(60.0);
        out["step.over"] = rig.share_over(0.1);
    }
}

// A minute after a first step, in trains of a length.
void first_steps(const bool realistic, Results& out) {
    const auto braking = [&](const Consist& consist, const double drop) {
        Rig rig(consist, realistic);
        rig.charged(5.0);
        rig.run(60.0);
        rig.brake(drop, Handle::lap_feed);
        rig.run(60.0);
        return rig.share_over(0.3);
    };
    Consist cars{.engines = {passenger_engine}, .wagon = coach, .wagons = 10};
    out["step.first"] = braking(cars, 0.3);
    cars.wagons = 20;
    out["step.first.20"] = braking(cars, 0.3);
    cars = {.engines = {vl10_section, vl10_section}, .wagon = gondola, .wagons = 100};
    out["step.loaded"] = braking(cars, 0.5);
    cars.wagon.mass = 24.0;
    out["step.empty"] = braking(cars, 0.4);
}

void releases(const bool realistic, Results& out) {
    const Consist hundred{.engines = {vl10_section, vl10_section}, .wagon = gondola, .wagons = 100};
    {
        // IV till the tail's cylinder no longer rises, 5 s more, I until the
        // УР is 0.6 over the charging pressure, II.
        Rig rig(hundred, realistic);
        rig.charged(5.0);
        rig.run(60.0);
        rig.brake(0.7, Handle::lap_feed);
        double last = 0.0, still = 0.0;
        const std::size_t tail = rig.size() - 1;
        (void)rig.until(
            [&] {
                const double now = rig.cylinder(tail);
                still = now > last + 0.001 || now < 0.1 ? 0.0 : still + tick;
                last = (std::max)(last, now);
                return still >= 5.0;
            },
            120.0);
        rig.handle(Handle::charge);
        const double start = rig.time();
        const double from = rig.cylinder(tail);
        double begun = never, off = never;
        rig.run(150.0, [&] {
            if (rig.driver().brake == Handle::charge && rig.ur() >= 5.6) rig.handle(Handle::running);
            if (std::isnan(begun) && rig.cylinder(tail) < from - 0.03) begun = rig.time() - start;
            if (std::isnan(off) && rig.highest_cylinder() < 0.4) off = rig.time() - start;
        });
        out["release.tail"] = begun;
        out["release.step"] = off;
    }
    {
        Rig rig(hundred, realistic);
        rig.charged(5.0);
        rig.run(60.0);
        rig.brake(1.6, Handle::lap_feed);
        rig.run(60.0);
        rig.handle(Handle::running);
        out["release.full"] = rig.until([&] { return rig.highest_cylinder() < 0.4; }, 200.0);
    }
    {
        Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 15}, realistic);
        rig.charged(5.0);
        rig.run(60.0);
        rig.brake(0.6, Handle::lap_feed);
        rig.run(30.0);
        rig.handle(Handle::charge);
        out["release.pass"] = rig.until(
            [&] {
                if (rig.ur() >= 5.0) rig.handle(Handle::running);
                return rig.highest_cylinder() < 0.4;
            },
            120.0);
    }
}

// The push in I by the pipe's length: the table's 0.80 MPa of the main
// reservoir over a pipe at 0.53.
void push_table(const bool realistic, Results& out) {
    constexpr double mpa = 1.0 / 0.0980665;
    for (const int length : {50, 100, 150, 200, 300, 400}) {
        const EngineStock engine{.mass = 120.0, .length = 20.0, .main_reservoir = 1000.0, .distributor = formats::BrakeDistributor::vr483};
        const auto cars = static_cast<std::size_t>(std::lround((length - engine.length) / 14.0));
        WagonStock wagon = gondola;
        wagon.length = (length - engine.length) / static_cast<double>(cars);
        Rig rig({.engines = {engine}, .wagon = wagon, .wagons = cars}, realistic);
        rig.charged(0.53 * mpa, 0.80 * mpa);
        rig.run(1.0);
        const double from = rig.head();
        rig.handle(Handle::charge);
        double half = 0.0, one = 0.0, top = 0.0;
        const double start = rig.time();
        rig.run(2.0, [&] {
            const double t = rig.time() - start;
            top = (std::max)(top, rig.head() - from);
            if (t < 0.5 + 0.5 * tick) half = top;
            if (t < 1.0 + 0.5 * tick) one = top;
        });
        const std::string metres = std::to_string(length);
        if (length != 300) out["push.1." + metres] = one;
        if (length != 50) out["push.2." + metres] = top;
        if (length == 400) out["push.build"] = half / one;
    }
}

void push_trains(const bool realistic, Results& out) {
    {
        // The real ЭП2К with 14 cars, its main reservoirs near 9, at 5.1.
        Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 14}, realistic);
        rig.charged(5.1, 8.9);
        rig.run(10.0);
        rig.handle(Handle::charge);
        double top = 0.0;
        rig.run(2.0, [&] { top = (std::max)(top, rig.head()); });
        out["push.ep2k"] = top;
        out["push.ep2k.ur"] = rig.ur();
        rig.run(3.0);
        out["push.ep2k.hold"] = rig.head();
    }
    {
        // The testers' case: 781 m of loaded cars, condition 6, I after a
        // step of 0.7; II from the sixth second (a second run).
        const Consist consist{.engines = {diesel_section, diesel_section}, .wagon = gondola, .wagons = 54};
        for (const bool hold : {true, false}) {
            Rig rig(consist, realistic, 6);
            rig.charged(5.2, 8.7);
            rig.run(60.0);
            rig.brake(0.7, Handle::lap_feed);
            rig.run(60.0);
            const double from = rig.head();
            const double start = rig.time();
            rig.handle(Handle::charge);
            if (hold) {
                rig.run(11.0, [&] {
                    const double t = rig.time() - start;
                    if (t < 1.0 + 0.5 * tick) out["push.2te.1"] = rig.head() - from;
                    if (t < 3.0 + 0.5 * tick) out["push.2te.3"] = rig.head();
                    if (t < 6.0 + 0.5 * tick) out["push.2te.6"] = rig.head();
                });
                out["push.2te.11"] = rig.head();
                (void)rig.until([&] { return rig.ur() >= 7.0; }, 60.0);
                out["push.lead"] = rig.head() - rig.ur();
            } else {
                rig.run(6.0);
                rig.handle(Handle::running);
                const double top = rig.head();
                const double fall = rig.until([&] { return rig.head() <= 5.6; }, 60.0);
                out["push.2te.fall"] = (top - 5.6) / fall;
            }
        }
    }
    {
        double rise[2]{};
        for (const int k : {0, 1}) {
            Rig rig({.engines = {passenger_engine}, .wagon = k == 0 ? coach : gondola, .wagons = k == 0 ? 7u : 60u}, realistic);
            rig.charged(5.0, 8.7);
            rig.run(5.0);
            const double from = rig.head();
            rig.handle(Handle::charge);
            rig.run(2.0);
            rise[k] = rig.head() - from;
        }
        out["push.length"] = rise[0] / rise[1];
    }
}

void overcharge(const bool realistic, Results& out) {
    Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 14}, realistic);
    rig.charged(5.0);
    rig.run(20.0);
    rig.handle(Handle::charge);
    (void)rig.until([&] { return rig.ur() >= 6.4; }, 60.0);
    rig.handle(Handle::running);
    double top = 0.0;
    const auto watch = [&] { top = (std::max)(top, rig.highest_cylinder()); };
    (void)rig.until(
        [&] {
            watch();
            return rig.ur() <= 5.8;
        },
        600.0);
    out["stab.train"] = rig.until(
        [&] {
            watch();
            return rig.ur() <= 5.6;
        },
        300.0);
    out["stab.brakes"] = top;
}

// The head to tail drop in II, the minute in III, the УР's leak in IV by the
// brakes' condition.
void worn_train(const bool realistic, Results& out, const int condition, const std::size_t wagons) {
    Rig rig({.engines = {vl10_section, vl10_section}, .wagon = tank, .wagons = wagons}, realistic, condition);
    rig.charged(5.0);
    rig.run(340.0);
    Jerk jerk;
    rig.run(60.0, [&] { jerk(rig.head()); });
    if (condition == 6 && wagons < 80) out["jerk.long"] = jerk.most();
    const std::string c = std::to_string(condition);
    out[(wagons > 80 ? "drop.400." : "drop.300.") + c] = rig.head() - rig.tail();
    if (condition == 3 || wagons > 80) return;
    rig.handle(Handle::lap);
    const double from = rig.head();
    double top = 0.0;
    rig.run(60.0, [&] { top = (std::max)(top, rig.highest_cylinder()); });
    out["iii.fall." + c] = from - rig.head();
    if (condition > 1) out["iii.brakes." + c] = top;
}

void short_leaky_train(const bool realistic, Results& out) {
    Rig rig({.engines = {vl10_section, vl10_section}, .wagon = tank, .wagons = 5}, realistic, 6);
    rig.charged(5.0);
    rig.run(120.0);
    Jerk jerk;
    rig.run(60.0, [&] { jerk(rig.head()); });
    out["jerk.short"] = jerk.most();
}

void reservoir_leak(const bool realistic, Results& out) {
    for (const int condition : {1, 5, 10}) {
        Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 2}, realistic, condition);
        rig.charged(5.0);
        rig.run(20.0);
        rig.handle(Handle::lap_feed);
        const double from = rig.ur();
        rig.run(180.0);
        out["ur.leak." + std::to_string(condition)] = from - rig.ur();
    }
}

// The 483's softness on its stand: the pipe let down at a steady rate.
void softness(const bool, Results& out) {
    const auto run = [](const double from, const double to, const double seconds) {
        pn::Network net;
        const auto devices = simulation::device_data();
        const auto air = net.add_atmosphere();
        const double p = pn::from_kgf(from);
        const auto pipe = net.add_atmosphere(p);
        const auto reservoir = net.add_volume(devices->car.reservoir, p);
        const auto cylinder = pn::add_cylinder(net, air, devices->car.cylinder, pn::standard_atmosphere);
        (void)pn::add_distributor_483(net, pipe, reservoir, cylinder.chamber, air, devices->vr483, p, p, pn::LoadMode483::loaded,
                                      pn::ReleaseMode483::flat);
        double top = 0.0;
        for (double t = -30.0; t < seconds + 60.0; t += tick) {
            net.set_pressure(pipe, pn::from_kgf(from + (to - from) * std::clamp(t / seconds, 0.0, 1.0)));
            net.advance(tick);
            top = (std::max)(top, pn::to_kgf(net.pressure(cylinder.chamber)));
        }
        return top;
    };
    out["483.soft"] = run(5.1, 4.9, 50.0);
    out["483.soft.732"] = run(6.1, 5.8, 55.0);
}

void emergencies(const bool realistic, Results& out) {
    // The wave: the train's length to the last car's cylinder over the time
    // from the handle to that cylinder's start (Krylov p. 23).
    const auto wave = [&](Rig& rig, const double length) {
        rig.handle(Handle::emergency);
        const double t = rig.until([&] { return rig.cylinder(rig.size() - 1) > 0.05; }, 30.0);
        return length / t;
    };
    {
        Rig rig({.engines = {vl10_section, vl10_section}, .wagon = gondola, .wagons = 100}, realistic);
        rig.charged(5.4);
        rig.run(60.0);
        out["wave.483"] = wave(rig, 2.0 * vl10_section.length + 100.0 * gondola.length);
    }
    {
        Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 20}, realistic);
        rig.charged(5.0);
        rig.run(60.0);
        rig.handle(Handle::emergency);
        const double start = rig.time();
        double at = never;
        rig.run(20.0, [&] {
            const double t = rig.time() - start;
            if (std::isnan(at) && rig.cylinder(rig.size() - 1) > 0.05) at = t;
            if (t < 5.0 + 0.5 * tick) out["vi.pass.5"] = rig.pipe(1);
        });
        out["vi.pass.20"] = rig.pipe(1);
        out["wave.292"] = (passenger_engine.length + 20.0 * coach.length) / at;
    }
    {
        Rig rig({.engines = {diesel_section, diesel_section}, .wagon = gondola, .wagons = 33}, realistic);
        rig.charged(5.2);
        rig.run(30.0);
        rig.handle(Handle::emergency);
        rig.run(30.0);
        rig.handle(Handle::running);
        rig.run(60.0);
        out["vi.front"] = static_cast<double>(rig.train().emergency_cars());
    }
}

void epk(const bool realistic, Results& out) {
    std::map<Handle, double> at;
    for (const auto position : {Handle::charge, Handle::running, Handle::lap, Handle::lap_feed, Handle::service, Handle::emergency}) {
        Rig rig({.engines = {passenger_engine}, .wagon = gondola, .wagons = 5}, realistic);
        const auto open = std::make_shared<bool>(false);
        rig.train().set_module(0, std::make_unique<EpkModule>(rig.handles(), open));
        rig.charged(5.0);
        rig.run(20.0);
        *open = true;
        rig.handle(position);
        rig.run(120.0);
        at[position] = rig.head();
    }
    out["epk.ii"] = at[Handle::running];
    out["epk.i"] = at[Handle::charge] - at[Handle::running];
    out["epk.iv"] = at[Handle::lap_feed] - at[Handle::running];
    out["epk.iii"] = at[Handle::lap];
    out["epk.v"] = at[Handle::service];
    out["epk.vi"] = at[Handle::emergency];
}

void open_cocks(const bool realistic, Results& out) {
    {
        Rig rig({.engines = {vl10_section, vl10_section}}, realistic);
        rig.charged(5.0);
        rig.run(10.0);
        rig.end_cock(1, true);
        rig.run(10.0);
        out["cock.front"] = rig.pipe(0);
        out["cock.rear"] = rig.pipe(1);
    }
    {
        Rig rig({.engines = {vl10_section, vl10_section}, .wagon = gondola, .wagons = 60}, realistic);
        rig.charged(5.0);
        rig.run(60.0);
        const double from = rig.head();
        const std::size_t tail = rig.size() - 1;
        rig.end_cock(tail, true);
        double low = from, emergency = 0.0;
        bool lamp = false;
        const auto watch = [&] {
            low = (std::min)(low, rig.head());
            emergency = (std::max)(emergency, static_cast<double>(rig.train().emergency_cars()));
            for (std::size_t i = 0; i < rig.engines(); ++i) lamp = lamp || rig.train().cars()[i].sensor418;
        };
        rig.run(10.0, watch);
        rig.end_cock(tail, false);
        out["t07.fall"] = from - low;
        out["t07.418"] = lamp ? 1.0 : 0.0;
        out["t07.share"] = emergency / static_cast<double>(rig.size());
        out["t07.back"] = rig.until([&] { return rig.head() >= rig.ur() - 0.15; }, 300.0);
    }
    {
        Rig rig({.engines = {passenger_engine}, .wagon = coach, .wagons = 15}, realistic);
        rig.charged(5.0);
        rig.run(60.0);
        (void)rig.train().take_accelerators_fired();
        rig.end_cock(rig.size() - 1, true);
        rig.run(10.0);
        rig.end_cock(rig.size() - 1, false);
        rig.run(5.0);
        double head = 0.0, tail = 0.0;
        for (const auto car : rig.train().take_accelerators_fired()) (car <= 8 ? head : tail) += 1.0;
        out["blow.head"] = head;
        out["blow.tail"] = tail;
    }
}

void electro_pneumatic(const bool realistic, Results& out) {
    Rig rig({.engines = {with_ep(passenger_engine)}, .wagon = with_ep(coach), .wagons = 20}, realistic);
    rig.charged(5.0);
    rig.run(20.0);
    rig.driver().ep_brake = true;
    rig.handle(Handle::ep_service);
    const double start = rig.time();
    std::vector<double> at(rig.size(), never);
    rig.run(10.0, [&] {
        for (std::size_t i = 1; i < rig.size(); ++i)
            if (std::isnan(at[i]) && rig.cylinder(i) >= 3.0) at[i] = rig.time() - start;
    });
    double least = 1e9, most = 0.0, sum = 0.0;
    for (std::size_t i = 1; i < rig.size(); ++i) {
        least = (std::min)(least, at[i]);
        most = (std::max)(most, at[i]);
        sum += at[i];
    }
    out["ep.fill"] = sum / static_cast<double>(rig.size() - 1);
    out["ep.spread"] = (most / least - 1.0) * 100.0;
    out["ep.full"] = rig.cylinder(1);
    {
        // Released from full.
        Rig off({.engines = {with_ep(passenger_engine)}, .wagon = with_ep(coach), .wagons = 5}, realistic);
        off.charged(5.0);
        off.run(20.0);
        off.driver().ep_brake = true;
        off.handle(Handle::ep_service);
        off.run(10.0);
        off.handle(Handle::running);
        double from = never;
        const double all = off.until(
            [&] {
                if (std::isnan(from) && off.cylinder(1) <= 3.8) from = off.time();
                return off.cylinder(1) <= 0.4;
            },
            60.0);
        out["ep.release.000"] = std::isnan(all) ? never : off.time() - from;
    }
    rig.run(390.0);
    out["ep.hold"] = rig.cylinder(1);
}

void auto_mode(const bool realistic, Results& out) {
    const std::array<std::pair<const char*, double>, 3> loads{{{"auto.empty", 23.0}, {"auto.half", 60.0}, {"auto.full", 94.0}}};
    for (const auto& [id, mass] : loads) {
        WagonStock wagon = gondola;
        wagon.mass = mass;
        Rig rig({.engines = {vl10_section}, .wagon = wagon, .wagons = 3}, realistic, 0, true);
        rig.charged(5.0);
        rig.run(20.0);
        rig.brake(1.7, Handle::lap_feed);
        rig.run(60.0);
        out[id] = rig.cylinder(1);
    }
}

// The ЭПК on a stand's pipe that nothing feeds (Krylov, fig. 257), tripped.
void stand_epk(const bool, Results& out) {
    pn::Network net;
    const auto air = net.add_atmosphere();
    const auto pipe = net.add_volume(55.0 * pn::litre, pn::from_kgf(5.0));
    const auto epk = pn::add_epk_150(net, pipe, air, simulation::device_data()->epk150);
    pn::set_tripped(net, epk, true);
    bool open = false;
    out["epk.close"] = never;
    for (double t = 0.0; t < 60.0; t += tick) {
        net.advance(tick);
        const bool up = net.piston_position(epk.breakaway) > 0.0;
        if (open && !up) {
            out["epk.close"] = pn::to_kgf(net.pressure(pipe));
            break;
        }
        open = open || up;
    }
}

struct Job {
    std::vector<const char*> ids; // the prefixes of the rows it fills
    bool stand = false;           // of the library's parts alone: no realistic air's
    std::function<void(bool realistic, Results& out)> run;
};
// A train of `wagons` tank cars at a condition of its brakes.
auto worn(const int condition, const std::size_t wagons) {
    return [=](const bool realistic, Results& out) { worn_train(realistic, out, condition, wagons); };
}

const std::vector<Job>& jobs() {
    static const std::vector<Job> all{
        // The longest first: the threads end together.
        {{"charge."}, false, long_charge},
        {{"drop.300.1", "iii.fall.1"}, false, worn(1, 75)},
        {{"drop.300.3"}, false, worn(3, 75)},
        {{"drop.300.6", "iii.fall.6", "iii.brakes.6", "jerk.long"}, false, worn(6, 75)},
        {{"drop.300.10", "iii.fall.10", "iii.brakes.10"}, false, worn(10, 75)},
        {{"drop.400.6"}, false, worn(6, 100)},
        {{"release."}, false, releases},
        {{"push.2te", "push.ep2k", "push.length", "push.lead"}, false, push_trains},
        {{"step.first", "step.empty", "step.loaded"}, false, first_steps},
        {{"step.2te10", "step.fall", "step.ep", "step.over"}, false, steps},
        {{"wave.", "vi.pass", "vi.front"}, false, emergencies},
        {{"ep."}, false, electro_pneumatic},
        {{"cock.", "t07.", "blow."}, false, open_cocks},
        {{"stab."}, false, overcharge},
        {{"push.1", "push.2.", "push.build"}, false, push_table},
        {{"hump.zero", "hump.ahead", "hump.step", "hump.full", "hump.brakes", "ur.step", "ur.full"}, false, short_train},
        {{"i."}, false, empty_i_ii},
        {{"emu.", "vi.emu", "ep.release.001"}, false, multiple_unit},
        {{"ur.leak"}, false, reservoir_leak},
        {{"jerk.short"}, false, short_leaky_train},
        {{"epk."}, false, epk},
        {{"ur.charge", "ur.straight", "hump.lone", "vi.ur", "vi.straight", "vi.lone", "vi.half"}, false, lone_engine},
        {{"auto."}, false, auto_mode},
        {{"395.v", "395.sens"}, true, stand_service},
        {{"395.ii.", "395.i.", "395.peak"}, true, stand_charge},
        {{"395.stab"}, true, stand_overcharge},
        {{"395.leak", "395.hold", "395.jerk", "395.iii"}, true, stand_leaks},
        {{"395.iv", "395.warm", "395.ur"}, true, stand_lap},
        {{"epk.close"}, true, stand_epk},
        {{"loco.flow", "loco.leak", "loco.open"}, true, stand_locomotive},
        {{"loco.418"}, false, sensor_418},
        {{"483."}, true, softness},
    };
    return all;
}

// The ids asked for: a comma separated list of prefixes, empty for all.
bool asked(const std::string& filter, const std::string_view id) {
    if (filter.empty()) return true;
    std::stringstream list(filter);
    for (std::string prefix; std::getline(list, prefix, ',');)
        if (!prefix.empty() && id.starts_with(prefix)) return true;
    return false;
}
// Whether a job that fills the rows under `ids` fills one asked for.
bool wanted(const std::string& filter, const std::vector<const char*>& ids) {
    if (filter.empty()) return true;
    for (const auto& group : groups())
        for (const auto& row : group.rows)
            if (asked(filter, row.id))
                for (const std::string_view id : ids)
                    if (std::string_view(row.id).starts_with(id)) return true;
    return false;
}

std::string number(const double v) {
    if (std::isnan(v)) return "нет";
    if (std::isinf(v)) return v > 0.0 ? "∞" : "-∞";
    const double size = std::abs(v);
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.*f", size >= 100.0 ? 0 : size >= 10.0 ? 1 : size >= 1.0 ? 2 : 3, v);
    std::string text = buffer;
    // -0.000 is 0.000.
    if (text.front() == '-' && text.find_first_not_of("-0.") == std::string::npos) text.erase(0, 1);
    std::replace(text.begin(), text.end(), '.', ',');
    return text;
}

std::string bound(const double v) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%g", v);
    std::string text = buffer;
    std::replace(text.begin(), text.end(), '.', ',');
    return text;
}

std::string tolerance(const CatalogueRow& r) {
    if (std::isinf(r.low) && std::isinf(r.high)) return "—";
    if (std::isinf(r.high)) return "≥" + bound(r.low);
    if (std::isinf(r.low) || (r.low == 0.0 && r.high > 0.0 && !(r.value < -1e-6))) return "≤" + bound(r.high);
    if (r.low == r.high) return bound(r.low);
    return bound(r.low) + "–" + bound(r.high);
}

std::string before_text(const std::vector<CatalogueValue>& before, const std::string& id) {
    for (const auto& b : before)
        if (b.id == id) return number(b.value);
    return "—";
}

const char* origin_word(const int origin) {
    switch (origin) {
    case 1: return "норма";
    case 2: return "учебник";
    case 3: return "тестеры";
    default: return "нынешняя";
    }
}

} // namespace

const char* status_word(const CatalogueRow::Status status) {
    using S = CatalogueRow::Status;
    switch (status) {
    case S::ok: return "да";
    case S::known: return "нет (известно)";
    case S::open: return "вопрос";
    case S::failed: return "НЕТ";
    case S::worse: return "НЕТ: хуже, чем в списке";
    case S::gone: return "да: убрать из списка расхождений";
    case S::not_run: return "—";
    }
    return "";
}

std::vector<CatalogueRow> run_catalogue(const CatalogueOptions& options) {
    std::vector<const Job*> queue;
    for (const auto& job : jobs())
        if (!(job.stand && options.realistic) && wanted(options.filter, job.ids)) queue.push_back(&job);
    std::vector<Results> results(queue.size());
    std::vector<std::string> errors(queue.size());
    std::atomic<std::size_t> next{0};
    const unsigned count = options.threads > 0 ? options.threads : std::clamp(std::thread::hardware_concurrency() / 2, 1u, 8u);
    {
        std::vector<std::jthread> workers;
        for (unsigned k = 0; k < (std::min)(count, static_cast<unsigned>(queue.size())); ++k) {
            workers.emplace_back([&] {
                for (std::size_t i = next++; i < queue.size(); i = next++) {
                    try {
                        queue[i]->run(options.realistic, results[i]);
                    } catch (const std::exception& e) {
                        errors[i] = e.what();
                    }
                }
            });
        }
    }
    for (const auto& e : errors)
        if (!e.empty()) throw std::runtime_error("catalogue: " + e);
    Results all;
    for (auto& r : results) all.merge(r);

    std::vector<CatalogueRow> rows;
    using S = CatalogueRow::Status;
    for (const auto& group : groups()) {
        for (const auto& ref : group.rows) {
            if (!asked(options.filter, ref.id)) continue;
            CatalogueRow row{.id = ref.id, .group = group.title, .what = ref.what, .unit = ref.unit, .source = ref.source,
                             .origin = ref.origin, .low = ref.low, .high = ref.high};
            const auto found = all.find(ref.id);
            if (found == all.end()) {
                rows.push_back(std::move(row));
                continue;
            }
            row.value = found->second;
            // Within the tolerance to the last figure printed of it.
            const double slack = 1e-6;
            const bool within = !std::isnan(row.value) && row.value >= row.low - slack && row.value <= row.high + slack;
            const Known* listed = nullptr;
            if (!options.realistic)
                for (const auto& k : known_differences())
                    if (row.id == k.id) listed = &k;
            if (listed) row.note = listed->why;
            if (std::isinf(row.low) && std::isinf(row.high)) {
                row.status = S::open;
            } else if (within) {
                row.status = listed ? S::gone : S::ok;
            } else if (!listed) {
                row.status = S::failed;
            } else {
                // No further out than it was when it was listed (a twentieth
                // of its way out: the runs' last figures move with the sums).
                const double at = listed->at;
                const bool no_worse = std::isnan(at)      ? true
                                      : std::isnan(row.value) ? false
                                      : at > row.high     ? row.value > row.high && row.value <= at + 0.05 * (at - row.high)
                                                          : row.value < row.low && row.value >= at - 0.05 * (row.low - at);
                row.status = no_worse ? S::known : S::worse;
            }
            rows.push_back(std::move(row));
        }
    }
    // A listed difference with no such reference: a slip in the list.
    if (!options.realistic) {
        for (const auto& k : known_differences()) {
            const bool there = std::any_of(groups().begin(), groups().end(), [&](const Group& g) {
                return std::any_of(g.rows.begin(), g.rows.end(), [&](const Reference& r) { return std::string_view(r.id) == k.id; });
            });
            if (!there) throw std::logic_error(std::string("catalogue: no reference ") + k.id);
        }
    }
    return rows;
}

std::string catalogue_text(const std::vector<CatalogueRow>& rows, const std::vector<CatalogueValue>& before) {
    std::ostringstream out;
    std::string group;
    std::map<CatalogueRow::Status, int> count;
    for (const auto& r : rows) {
        if (r.group != group) {
            out << (group.empty() ? "" : "\n") << r.group << '\n';
            group = r.group;
        }
        ++count[r.status];
        out << (r.good() ? "  " : "! ") << r.id << ": " << r.what << ": ";
        if (r.status == CatalogueRow::Status::not_run) {
            out << "не считалось\n";
            continue;
        }
        out << number(r.value) << (r.unit.empty() ? "" : " " + r.unit);
        if (!before.empty()) out << " (было " << before_text(before, r.id) << ")";
        out << "; эталон " << tolerance(r) << " [" << r.source << "] " << status_word(r.status);
        if (!r.note.empty()) out << ": " << r.note;
        out << '\n';
    }
    using S = CatalogueRow::Status;
    out << "\nСовпадает " << count[S::ok] << ", известных расхождений " << count[S::known] << ", вопросов " << count[S::open];
    if (const int bad = count[S::failed] + count[S::worse] + count[S::gone]; bad > 0) out << ", НЕ ТАК " << bad;
    out << ".\n";
    return out.str();
}

std::string catalogue_markdown(const std::vector<CatalogueRow>& rows, const std::vector<CatalogueValue>& before) {
    std::ostringstream out;
    std::string group;
    for (const auto& r : rows) {
        if (r.group != group) {
            out << (group.empty() ? "" : "\n") << "**" << r.group << "**\n\n";
            out << "| Что | Эталон | " << (before.empty() ? "" : "Было | ") << "Модель | Сходится | Источник |\n";
            out << "|---|---|" << (before.empty() ? "" : "---|") << "---|---|---|\n";
            group = r.group;
        }
        const std::string unit = r.unit.empty() ? "" : " " + r.unit;
        out << "| " << r.what << " | " << tolerance(r) << (tolerance(r) == "—" ? "" : unit) << " | ";
        if (!before.empty()) out << before_text(before, r.id) << " | ";
        out << (r.status == CatalogueRow::Status::not_run ? "—" : number(r.value)) << " | " << status_word(r.status) << " | " << origin_word(r.origin)
            << ": " << r.source << " |\n";
    }
    return out.str();
}

std::string catalogue_values(const std::vector<CatalogueRow>& rows) {
    std::ostringstream out;
    out.precision(9);
    for (const auto& r : rows) {
        if (r.status == CatalogueRow::Status::not_run) continue;
        out << r.id << ';';
        if (std::isnan(r.value)) out << "nan";
        else out << r.value;
        out << '\n';
    }
    return out.str();
}

std::vector<CatalogueValue> read_catalogue_values(const std::string& text) {
    std::vector<CatalogueValue> out;
    std::stringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        const auto at = line.find(';');
        if (at == std::string::npos) continue;
        const std::string value = line.substr(at + 1);
        out.push_back({line.substr(0, at), value.starts_with("nan") ? never : std::atof(value.c_str())});
    }
    return out;
}

} // namespace openrts::tool
