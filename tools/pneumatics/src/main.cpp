// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// openrts-pneumatics: the component pneumatics against the realistic air
// (docs/pneumatics.md, levels 4 and 6).
//
//   openrts-pneumatics compare [--scenario name[,name]|all] [--cars N] [--stock freight|passenger|ep] [--out folder]
//     runs each scenario on a train (an engine with the keyboard driver's
//     395 and N cars: loaded freight cars with ВР 483, passenger cars with
//     ВР 292, or with ЭВР 305 and the ЭПТ: then also the scenario "ep",
//     braking in VЭ) under the realistic air and
//     under the physical air (TrainSettings::physical_air), and writes
//     <scenario>.csv (every 0.25 s: the УР, the pipe and the cylinder at the
//     first, middle and last car under both) and <scenario>.html (the plots,
//     their values under the pointer, a table), and index.html.
//   openrts-pneumatics bench [--trains T] [--cars N] [--seconds S] [--stock freight|passenger|ep]
//     steps T trains of N cars (each its own phase: charging, braking,
//     lapped, releasing) under both models and prints the time per car per
//     step (the whole train's step, the pneumatics' share by the difference).
//   openrts-pneumatics describe [prefix] [--root <installation>] [--json5] [--changed]
//     the devices' parameters (docs/pneumatics.md, "Device data"): each
//     key, value, unit, origin class and source, those under `prefix` (a
//     section such as vr483, or vr483.hole_32). --root reads that
//     installation's TRAINS/OPENRTS/PNEUMATICS files over the built-in
//     values (a changed one marked *); --json5 writes them as a file to
//     start one's own from; --changed only those that differ.
//   openrts-pneumatics catalogue [ids] [--realistic] [--markdown] [--values file] [--before file] [--threads N]
//     the catalogue of references (docs/pneumatics.md, "The catalogue of
//     references"): every norm's, book's and tester's figure the brakes
//     must come to, what the pneumatics of parts comes to, and what it does
//     not yet. `ids`: only those starting so (395.,push.). --realistic runs
//     the realistic air (the trains only); --values keeps the figures in a
//     file, --before shows such a file's beside; --markdown prints a table.
//
// compare, bench and catalogue take --data <file>: a device data file (JSON5,
// as TRAINS/OPENRTS/PNEUMATICS's) over the built-in values: what a number
// changes, and what it costs, is seen without a rebuild.
//
// The stock is synthetic (stock.hpp): what is compared is the air, not a
// content's numbers.

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/pneumatics/params.hpp>
#include <openrts/simulation/pneumatic_devices.hpp>
#include <openrts/simulation/train.hpp>

#include "catalogue.hpp"
#include "stock.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {

using namespace openrts;
using Handle = simulation::DriverHandles::BrakeHandle;

struct Stock {
    std::string name = "freight"; // freight, passenger, ep
    formats::WagonDefinition engine;
    formats::WagonDefinition wagon;
    explicit Stock(std::string kind = "freight")
        : name(std::move(kind)), engine(tool::engine_definition({.ep = name == "ep"})),
          // A loaded gondola, or a passenger car: with the ЭПТ wired, ЭВР 305.
          wagon(tool::wagon_definition(name == "freight" ? tool::WagonStock{}
                                                         : tool::WagonStock{.freight = false, .mass = 58.0, .length = 24.5, .ep = name == "ep"})) {}
    [[nodiscard]] bool valid() const { return name == "freight" || name == "passenger" || name == "ep"; }
    // For the pages: "N loaded cars with ВР 483".
    [[nodiscard]] std::string cars_text(const std::size_t n) const {
        const std::string count = std::to_string(n);
        if (name == "passenger") return count + " пассажирских вагонов с ВР 292";
        if (name == "ep") return count + " пассажирских вагонов с ЭВР 305 (ВР 292 и ЭПТ)";
        return count + " гружёных вагонов с ВР 483";
    }
    [[nodiscard]] std::vector<simulation::CarSetup> cars(const std::size_t wagons) const {
        std::vector<simulation::CarSetup> out{{.definition = &engine}};
        for (std::size_t i = 0; i < wagons; ++i) out.push_back({.definition = &wagon});
        return out;
    }
};

struct Run {
    std::unique_ptr<simulation::TrackNetwork> network;
    std::unique_ptr<simulation::Train> train;
    std::shared_ptr<simulation::DriverHandles> driver;

    Run(const Stock& stock, const std::size_t wagons, const bool physical) {
        const double length = 40.0 + (std::max)(static_cast<double>(stock.wagon.length), 14.0) * static_cast<double>(wagons);
        network = simulation::straight_test_track(length + 400.0);
        simulation::TrainSettings settings;
        settings.brake_model = simulation::BrakeModel::realistic;
        settings.physical_air = physical;
        train = std::make_unique<simulation::Train>(stock.cars(wagons), settings);
        std::string error;
        if (!train->place(*network, 1, length + 200.0, true, &error)) throw std::runtime_error("the train is not placed: " + error);
        driver = simulation::attach_keyboard_driver(*train);
        if (!driver) throw std::runtime_error("no keyboard driver");
    }
};

// ---- compare ----------------------------------------------------------------------

struct Sample {
    float t{}, equalising{};
    std::array<float, 3> pipe{}, cylinder{}; // first, middle, last car
};

struct Scenario {
    const char* name;
    const char* title;       // Russian, for the page
    const char* description; // Russian
    // The driver's actions: called before every step with the time; true
    // while the scenario goes on.
    std::function<bool(double t, simulation::DriverHandles& d, const simulation::Train& train)> act;
    bool ep_only = false; // the ЭПТ's: only with --stock ep
};

std::vector<Scenario> scenarios() {
    std::vector<Scenario> out;
    // A full service from 5.0: V until the УР is 1.5 lower, III, then II.
    out.push_back({"service", "Полное служебное и отпуск", "II 20 с, V до снижения УР на 0,15 МПа, III 80 с, затем II до 260 с.",
                   [](const double t, simulation::DriverHandles& d, const simulation::Train&) {
                       if (t < 20.0) d.brake = Handle::running;
                       else if (d.brake == Handle::running && t < 30.0) d.brake = Handle::service;
                       if (d.brake == Handle::service && d.equalising <= d.charging_pressure - 1.5f) d.brake = Handle::lap;
                       if (t >= 100.0 && d.brake == Handle::lap) d.brake = Handle::running;
                       return t < 260.0;
                   }});
    // The first step 0.06 MPa, held in IV, then II.
    out.push_back({"step", "Ступень 0,06 МПа и отпуск", "II 20 с, V до снижения УР на 0,06 МПа, IV 120 с, затем II до 300 с.",
                   [](const double t, simulation::DriverHandles& d, const simulation::Train&) {
                       if (t < 20.0) d.brake = Handle::running;
                       else if (d.brake == Handle::running && t < 30.0) d.brake = Handle::service;
                       if (d.brake == Handle::service && d.equalising <= d.charging_pressure - 0.6f) d.brake = Handle::lap_feed;
                       if (t >= 140.0 && d.brake == Handle::lap_feed) d.brake = Handle::running;
                       return t < 300.0;
                   }});
    // A step from an overcharge (testers 2026-12-14: does it brake?): a
    // full service, released in I until the УР is 0.07 MPa over the
    // charging pressure (at most 15 s), II; at 160 s, the overcharge still
    // on, V until the УР is 0.06 MPa below where it stood, IV, II.
    out.push_back({"overcharge", "Ступень 0,06 МПа на сверхзарядке",
                   "II 20 с, полное служебное, III до 60 с, I до УР на 0,07 МПа выше зарядного (не дольше 15 с), II; на 160 с V до снижения УР на 0,06 МПа от его давления, IV до 280 с, затем II до 380 с.",
                   [from = 0.0f](const double t, simulation::DriverHandles& d, const simulation::Train&) mutable {
                       if (t < 20.0) {
                           d.brake = Handle::running;
                           from = 0.0f;
                       } else if (t < 60.0) {
                           if (d.brake == Handle::running) d.brake = Handle::service;
                           if (d.brake == Handle::service && d.equalising <= d.charging_pressure - 1.5f) d.brake = Handle::lap;
                       } else if (t < 75.0) {
                           if (d.brake == Handle::lap) d.brake = Handle::charge;
                           if (d.brake == Handle::charge && d.equalising >= d.charging_pressure + 0.7f) d.brake = Handle::running;
                       } else if (t < 160.0) {
                           d.brake = Handle::running;
                       } else if (t < 280.0) {
                           if (from == 0.0f) {
                               from = d.equalising;
                               d.brake = Handle::service;
                           }
                           if (d.brake == Handle::service && d.equalising <= from - 0.6f) d.brake = Handle::lap_feed;
                       } else {
                           d.brake = Handle::running;
                       }
                       return t < 380.0;
                   }});
    out.push_back({"emergency", "Экстренное", "II 20 с, VI до 80 с.",
                   [](const double t, simulation::DriverHandles& d, const simulation::Train&) {
                       d.brake = t < 20.0 ? Handle::running : Handle::emergency;
                       return t < 80.0;
                   }});
    // The ЭПТ: VЭ 4 s, lap (III), II (the 305's release), the 292s
    // released all the while.
    out.push_back({"ep", "Торможение ЭПТ и отпуск", "ЭПТ включён: II 20 с, VЭ 4 с, III до 60 с, затем II до 120 с.",
                   [](const double t, simulation::DriverHandles& d, const simulation::Train&) {
                       d.ep_brake = true;
                       d.brake = t < 20.0 ? Handle::running : t < 24.0 ? Handle::ep_service : t < 60.0 ? Handle::lap : Handle::running;
                       return t < 120.0;
                   },
                   true});
    // Charging an empty train in II.
    out.push_back({"charge", "Зарядка пустого поезда", "Все вагоны с нуля, ГР 9 кгс/см², II 600 с.",
                   [](const double, simulation::DriverHandles& d, const simulation::Train&) {
                       d.brake = Handle::running;
                       return true;
                   }});
    return out;
}

std::vector<Sample> run_scenario(const Stock& stock, const Scenario& s, const std::size_t wagons, const bool physical) {
    Run run(stock, wagons, physical);
    auto& train = *run.train;
    const bool charge = std::string(s.name) == "charge";
    // Charged and settled (60 s in II), or emptied for the charge.
    if (charge) {
        for (std::size_t i = 0; i < train.cars().size(); ++i) {
            const auto& c = train.cars()[i];
            train.set_air(i, {.pipe = 0.0f, .charging_pipe = 0.0f, .cylinder = 0.0f, .auxiliary = 0.0f, .control = 0.0f,
                              .main_reservoir = c.definition && c.definition->engine ? 9.0f : 0.0f});
        }
    } else {
        run.driver->brake = Handle::running;
        for (int i = 0; i < static_cast<int>(60.0 / simulation::train_step); ++i) train.step();
    }
    std::vector<Sample> out;
    const std::size_t n = train.cars().size();
    const std::array<std::size_t, 3> at{1, 1 + (n - 1) / 2, n - 1};
    const double end = charge ? 600.0 : 1e9;
    double t = 0.0;
    int k = 0;
    while (t < end) {
        if (!s.act(t, *run.driver, train)) break;
        train.step();
        t += simulation::train_step;
        if (++k % 5 == 0) {
            Sample sample{.t = static_cast<float>(t), .equalising = run.driver->equalising};
            for (std::size_t j = 0; j < 3; ++j) {
                sample.pipe[j] = train.cars()[at[j]].pipe;
                sample.cylinder[j] = train.cars()[at[j]].cylinder;
            }
            out.push_back(sample);
        }
    }
    return out;
}

std::string num(const double v, const int digits = 3) {
    char buffer[32];
    std::snprintf(buffer, sizeof buffer, "%.*f", digits, v);
    return buffer;
}

// atm (kgf/cm²) to MPa, as the books give the brakes' pressures.
constexpr double mpa = 0.0980665;

void write_csv(const std::filesystem::path& file, const std::vector<Sample>& old, const std::vector<Sample>& now) {
    std::ofstream out(file);
    out << "t_s;ur_old_mpa;ur_new_mpa;pipe_first_old;pipe_first_new;pipe_middle_old;pipe_middle_new;pipe_last_old;pipe_last_new;"
           "cyl_first_old;cyl_first_new;cyl_middle_old;cyl_middle_new;cyl_last_old;cyl_last_new\n";
    for (std::size_t i = 0; i < (std::min)(old.size(), now.size()); ++i) {
        out << num(old[i].t, 2) << ';' << num(old[i].equalising * mpa, 4) << ';' << num(now[i].equalising * mpa, 4);
        for (std::size_t j = 0; j < 3; ++j) out << ';' << num(old[i].pipe[j] * mpa, 4) << ';' << num(now[i].pipe[j] * mpa, 4);
        for (std::size_t j = 0; j < 3; ++j) out << ';' << num(old[i].cylinder[j] * mpa, 4) << ';' << num(now[i].cylinder[j] * mpa, 4);
        out << '\n';
    }
}

// The page's style: the reference palette's slots 1 and 2 (the new model
// blue, the old orange), light and dark, recessive grid and axes.
const char* page_style = R"(<style>
.viz-root { color-scheme: light; --surface-1:#ffffff; --surface-2:#f6f6f6; --text-primary:#191919; --text-secondary:#666666;
  --grid:#e6e6e6; --axis:#bdbdbd; --series-1:#257de0; --series-2:#f47230; font-family: system-ui, "Segoe UI", sans-serif;
  background: var(--surface-1); color: var(--text-primary); margin: 0; padding: 24px; }
@media (prefers-color-scheme: dark) {
  :root:where(:not([data-theme="light"])) .viz-root { color-scheme: dark; --surface-1:#191919; --surface-2:#222222;
    --text-primary:#efefef; --text-secondary:#9c9c9c; --grid:#2e2e2e; --axis:#4a4a4a; --series-1:#338ced; --series-2:#e76624; }
}
:root[data-theme="dark"] .viz-root { color-scheme: dark; --surface-1:#191919; --surface-2:#222222; --text-primary:#efefef;
  --text-secondary:#9c9c9c; --grid:#2e2e2e; --axis:#4a4a4a; --series-1:#338ced; --series-2:#e76624; }
h1 { font-size: 20px; font-weight: 600; margin: 0 0 4px; }
p.lead { color: var(--text-secondary); margin: 0 0 16px; font-size: 14px; }
.legend { display: flex; gap: 20px; font-size: 13px; color: var(--text-primary); margin: 0 0 12px; flex-wrap: wrap; }
.legend span::before { content: ""; display: inline-block; width: 18px; height: 2px; vertical-align: middle; margin-right: 6px;
  background: var(--sw); }
.grid { display: grid; grid-template-columns: repeat(auto-fill, minmax(320px, 1fr)); gap: 16px; }
.chart { background: var(--surface-1); position: relative; }
.chart h2 { font-size: 13px; font-weight: 600; margin: 0 0 4px; }
.chart svg { width: 100%; height: auto; display: block; overflow: visible; }
.chart text { fill: var(--text-secondary); font-size: 10px; }
.chart .gridline { stroke: var(--grid); stroke-width: 1; }
.chart .axis { stroke: var(--axis); stroke-width: 1; }
.chart .s1 { stroke: var(--series-1); stroke-width: 2; fill: none; stroke-linejoin: round; }
.chart .s2 { stroke: var(--series-2); stroke-width: 2; fill: none; stroke-linejoin: round; }
.chart .label1 { fill: var(--text-primary); }
.chart .cross { stroke: var(--text-secondary); stroke-width: 1; stroke-dasharray: 3 3; visibility: hidden; }
.tip { position: absolute; pointer-events: none; background: var(--surface-2); color: var(--text-primary); font-size: 12px;
  padding: 6px 8px; border-radius: 4px; box-shadow: 0 1px 4px rgba(0,0,0,.2); visibility: hidden; white-space: nowrap; }
.tip b { font-weight: 600; }
.tip .m1::before, .tip .m2::before { content: ""; display: inline-block; width: 10px; height: 2px; vertical-align: middle;
  margin-right: 4px; background: var(--series-1); }
.tip .m2::before { background: var(--series-2); }
details { margin-top: 24px; font-size: 12px; }
table { border-collapse: collapse; margin-top: 8px; }
td, th { padding: 2px 8px; text-align: right; border-bottom: 1px solid var(--grid); }
th { color: var(--text-secondary); font-weight: 500; }
a { color: var(--series-1); }
</style>
)";

// The pointer's crosshair and its values: each chart's samples are in
// data-* attributes (times, the new and the old series).
const char* page_script = R"(<script>
for (const chart of document.querySelectorAll('.chart')) {
  const svg = chart.querySelector('svg'), tip = chart.querySelector('.tip'), cross = chart.querySelector('.cross');
  const t = JSON.parse(chart.dataset.t), a = JSON.parse(chart.dataset.a), b = JSON.parse(chart.dataset.b);
  const x0 = +chart.dataset.x0, x1 = +chart.dataset.x1, t1 = +chart.dataset.tmax;
  svg.addEventListener('pointermove', e => {
    const box = svg.getBoundingClientRect(), vb = svg.viewBox.baseVal;
    const x = (e.clientX - box.left) * vb.width / box.width;
    if (x < x0 || x > x1) { tip.style.visibility = cross.style.visibility = 'hidden'; return; }
    const time = (x - x0) / (x1 - x0) * t1;
    let i = 0; while (i + 1 < t.length && t[i + 1] <= time) ++i;
    const px = x0 + t[i] / t1 * (x1 - x0);
    cross.setAttribute('x1', px); cross.setAttribute('x2', px); cross.style.visibility = 'visible';
    tip.innerHTML = '<b>' + t[i].toFixed(1) + ' с</b><br><span class="m1">новая ' + a[i].toFixed(3) + ' МПа</span><br>' +
                    '<span class="m2">прежняя ' + b[i].toFixed(3) + ' МПа</span>';
    const left = px * box.width / vb.width;
    tip.style.left = Math.min(left + 12, box.width - 150) + 'px'; tip.style.top = '28px'; tip.style.visibility = 'visible';
  });
  svg.addEventListener('pointerleave', () => { tip.style.visibility = cross.style.visibility = 'hidden'; });
}
</script>
)";

std::string chart(const std::string& title, const std::vector<Sample>& old, const std::vector<Sample>& now,
                  const std::function<float(const Sample&)>& value, const double top) {
    const double w = 360.0, h = 200.0, x0 = 40.0, x1 = w - 56.0, y0 = 12.0, y1 = h - 26.0;
    const std::size_t count = (std::min)(old.size(), now.size());
    const double tmax = count > 0 ? old[count - 1].t : 1.0;
    const auto px = [&](const double t) { return x0 + t / tmax * (x1 - x0); };
    const auto py = [&](const double v) { return y1 - std::clamp(v / top, 0.0, 1.0) * (y1 - y0); };
    std::ostringstream svg, ts, as, bs;
    svg << "<svg viewBox=\"0 0 " << w << ' ' << h << "\" role=\"img\" aria-label=\"" << title << "\">";
    // The grid: pressures every 0.1 MPa, time every 30 or 60 s.
    const double step = top > 0.4 ? 0.1 : 0.05;
    for (double v = 0.0; v <= top + 1e-9; v += step) {
        svg << "<line class=\"gridline\" x1=\"" << x0 << "\" x2=\"" << x1 << "\" y1=\"" << num(py(v), 1) << "\" y2=\"" << num(py(v), 1) << "\"/>";
        svg << "<text x=\"" << x0 - 4 << "\" y=\"" << num(py(v) + 3, 1) << "\" text-anchor=\"end\">" << num(v, step < 0.1 ? 2 : 1) << "</text>";
    }
    const double tstep = tmax > 400 ? 120.0 : tmax > 150 ? 60.0 : 20.0;
    for (double t = 0.0; t <= tmax + 1e-9; t += tstep)
        svg << "<text x=\"" << num(px(t), 1) << "\" y=\"" << y1 + 14 << "\" text-anchor=\"middle\">" << num(t, 0) << "</text>";
    svg << "<line class=\"axis\" x1=\"" << x0 << "\" x2=\"" << x1 << "\" y1=\"" << y1 << "\" y2=\"" << y1 << "\"/>";
    svg << "<text x=\"" << x0 - 14 << "\" y=\"" << y1 + 14 << "\" text-anchor=\"end\">с</text>";
    // Every sample's point (at most a few thousand: 0.25 s).
    const auto path = [&](const std::vector<Sample>& series, const char* cls) {
        std::ostringstream p;
        p << "<path class=\"" << cls << "\" d=\"";
        for (std::size_t i = 0; i < count; ++i) p << (i == 0 ? 'M' : 'L') << num(px(series[i].t), 1) << ' ' << num(py(value(series[i]) * mpa), 1);
        p << "\"/>";
        return p.str();
    };
    svg << path(old, "s2") << path(now, "s1");
    // Direct labels at the ends (two series), pulled apart when close.
    if (count > 0) {
        double ya = py(value(now[count - 1]) * mpa), yb = py(value(old[count - 1]) * mpa);
        if (std::abs(ya - yb) < 11.0) {
            const double mid = 0.5 * (ya + yb);
            const bool above = ya <= yb;
            ya = mid + (above ? -6.0 : 6.0);
            yb = mid + (above ? 6.0 : -6.0);
        }
        // Above the axis and its numbers, below the top.
        const double low = (std::max)(ya, yb) - (y1 - 4.0);
        if (low > 0.0) ya -= low, yb -= low;
        const double high = (y0 + 4.0) - (std::min)(ya, yb);
        if (high > 0.0) ya += high, yb += high;
        svg << "<text class=\"label1\" x=\"" << x1 + 4 << "\" y=\"" << num(ya + 3, 1) << "\">новая</text>";
        svg << "<text class=\"label1\" x=\"" << x1 + 4 << "\" y=\"" << num(yb + 3, 1) << "\">прежняя</text>";
    }
    svg << "<line class=\"cross\" y1=\"" << y0 << "\" y2=\"" << y1 << "\" x1=\"0\" x2=\"0\"/></svg>";
    ts << '[';
    as << '[';
    bs << '[';
    for (std::size_t i = 0; i < count; ++i) {
        if (i > 0) ts << ',', as << ',', bs << ',';
        ts << num(old[i].t, 2);
        as << num(value(now[i]) * mpa, 4);
        bs << num(value(old[i]) * mpa, 4);
    }
    ts << ']';
    as << ']';
    bs << ']';
    std::ostringstream out;
    out << "<div class=\"chart\" data-t='" << ts.str() << "' data-a='" << as.str() << "' data-b='" << bs.str() << "' data-x0=\"" << x0
        << "\" data-x1=\"" << x1 << "\" data-tmax=\"" << num(tmax, 2) << "\"><h2>" << title << "</h2>" << svg.str()
        << "<div class=\"tip\"></div></div>\n";
    return out.str();
}

void write_page(const std::filesystem::path& file, const Stock& stock, const Scenario& s, const std::size_t wagons, const std::vector<Sample>& old,
                const std::vector<Sample>& now) {
    std::ofstream out(file);
    out << "<!DOCTYPE html>\n<html lang=\"ru\"><head><meta charset=\"utf-8\"><title>" << s.title << " — пневматика</title>\n"
        << page_style << "</head>\n<body class=\"viz-root\">\n";
    out << "<h1>" << s.title << "</h1>\n<p class=\"lead\">" << s.description << " Локомотив и " << stock.cars_text(wagons)
        << ", кран 395. Давления в МПа над атмосферой. <a href=\"index.html\">Все сценарии</a> · <a href=\""
        << s.name << ".csv\">CSV</a></p>\n";
    out << "<div class=\"legend\"><span style=\"--sw: var(--series-1)\">новая: пневматика из деталей</span>"
           "<span style=\"--sw: var(--series-2)\">прежняя: реалистичный воздух</span></div>\n<div class=\"grid\">\n";
    const char* where[3] = {"первый вагон", "середина", "последний вагон"};
    double pipe_top = 0.0, cyl_top = 0.0;
    for (const auto* series : {&old, &now})
        for (const auto& x : *series)
            for (std::size_t j = 0; j < 3; ++j) {
                pipe_top = (std::max)(pipe_top, static_cast<double>(x.pipe[j]) * mpa);
                cyl_top = (std::max)(cyl_top, static_cast<double>(x.cylinder[j]) * mpa);
            }
    pipe_top = std::ceil(pipe_top * 10.0 + 1e-6) / 10.0;
    cyl_top = (std::max)(std::ceil(cyl_top * 20.0 + 1e-6) / 20.0, 0.05);
    out << chart("УР", old, now, [](const Sample& x) { return x.equalising; }, pipe_top);
    for (std::size_t j = 0; j < 3; ++j)
        out << chart(std::string("ТМ, ") + where[j], old, now, [j](const Sample& x) { return x.pipe[j]; }, pipe_top);
    for (std::size_t j = 0; j < 3; ++j)
        out << chart(std::string("ТЦ, ") + where[j], old, now, [j](const Sample& x) { return x.cylinder[j]; }, cyl_top);
    out << "</div>\n<details><summary>Таблица (каждые 5 с)</summary><table><tr><th>с</th>";
    for (const char* w : where) out << "<th>ТМ " << w << ", новая</th><th>прежняя</th>";
    for (const char* w : where) out << "<th>ТЦ " << w << ", новая</th><th>прежняя</th>";
    out << "</tr>\n";
    for (std::size_t i = 0; i < (std::min)(old.size(), now.size()); i += 20) {
        out << "<tr><td>" << num(old[i].t, 1) << "</td>";
        for (std::size_t j = 0; j < 3; ++j) out << "<td>" << num(now[i].pipe[j] * mpa) << "</td><td>" << num(old[i].pipe[j] * mpa) << "</td>";
        for (std::size_t j = 0; j < 3; ++j)
            out << "<td>" << num(now[i].cylinder[j] * mpa) << "</td><td>" << num(old[i].cylinder[j] * mpa) << "</td>";
        out << "</tr>\n";
    }
    out << "</table></details>\n" << page_script << "</body></html>\n";
}

int compare(const std::vector<std::string>& args) {
    std::string which = "all";
    std::size_t wagons = 60;
    std::filesystem::path folder = "pneumatics-compare";
    std::string kind = "freight";
    for (std::size_t i = 0; i < args.size(); ++i) {
        const bool has = i + 1 < args.size();
        if (args[i] == "--scenario" && has) which = args[++i];
        else if (args[i] == "--stock" && has) kind = args[++i];
        else if (args[i] == "--cars" && has) wagons = static_cast<std::size_t>(std::clamp(std::atoi(args[++i].c_str()), 1, 200));
        else if (args[i] == "--out" && has) folder = core::utf8_path(args[++i]);
        else {
            std::cerr << "compare: unknown argument " << args[i] << '\n';
            return 2;
        }
    }
    const Stock stock(kind);
    if (!stock.valid()) {
        std::cerr << "compare: no stock " << kind << " (freight, passenger, ep)\n";
        return 2;
    }
    std::filesystem::create_directories(folder);
    std::ostringstream index;
    index << "<!DOCTYPE html>\n<html lang=\"ru\"><head><meta charset=\"utf-8\"><title>Пневматика: прежняя и новая</title>\n" << page_style
          << "</head>\n<body class=\"viz-root\"><h1>Пневматика: прежняя и новая</h1><p class=\"lead\">Локомотив и " << stock.cars_text(wagons)
          << " (docs/pneumatics.md, уровень 4).</p><ul>\n";
    int ran = 0;
    for (const auto& s : scenarios()) {
        if (which != "all" && ("," + which + ",").find("," + std::string(s.name) + ",") == std::string::npos) continue;
        if (s.ep_only && stock.name != "ep") continue;
        const auto t0 = std::chrono::steady_clock::now();
        const auto old = run_scenario(stock, s, wagons, false);
        const auto t1 = std::chrono::steady_clock::now();
        const auto now = run_scenario(stock, s, wagons, true);
        const auto t2 = std::chrono::steady_clock::now();
        write_csv(folder / (std::string(s.name) + ".csv"), old, now);
        write_page(folder / (std::string(s.name) + ".html"), stock, s, wagons, old, now);
        index << "<li><a href=\"" << s.name << ".html\">" << s.title << "</a> — " << s.description << "</li>\n";
        const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        const auto& lo = old.back();
        const auto& ln = now.back();
        std::cout << s.name << ": " << old.size() << " samples; the last car's pipe " << num(lo.pipe[2] * mpa) << " / " << num(ln.pipe[2] * mpa)
                  << " MPa, cylinder " << num(lo.cylinder[2] * mpa) << " / " << num(ln.cylinder[2] * mpa) << " MPa (old / new); "
                  << num(ms(t0, t1), 0) << " / " << num(ms(t1, t2), 0) << " ms\n";
        ++ran;
    }
    index << "</ul></body></html>\n";
    std::ofstream(folder / "index.html") << index.str();
    if (ran == 0) {
        std::cerr << "compare: no scenario " << which << " (service, step, overcharge, emergency, charge, ep with --stock ep, all)\n";
        return 2;
    }
    std::cout << "written: " << core::path_text(std::filesystem::absolute(folder / "index.html")) << '\n';
    return 0;
}

// ---- bench ------------------------------------------------------------------------

int bench(const std::vector<std::string>& args) {
    std::size_t trains = 8, wagons = 70;
    double seconds = 120.0;
    std::string kind = "freight";
    for (std::size_t i = 0; i < args.size(); ++i) {
        const bool has = i + 1 < args.size();
        if (args[i] == "--trains" && has) trains = static_cast<std::size_t>(std::clamp(std::atoi(args[++i].c_str()), 1, 1000));
        else if (args[i] == "--cars" && has) wagons = static_cast<std::size_t>(std::clamp(std::atoi(args[++i].c_str()), 1, 200));
        else if (args[i] == "--seconds" && has) seconds = std::clamp(std::atof(args[++i].c_str()), 1.0, 3600.0);
        else if (args[i] == "--stock" && has) kind = args[++i];
        else {
            std::cerr << "bench: unknown argument " << args[i] << '\n';
            return 2;
        }
    }
    const Stock stock(kind);
    if (!stock.valid()) {
        std::cerr << "bench: no stock " << kind << " (freight, passenger, ep)\n";
        return 2;
    }
    double per_car[2]{};
    for (const bool physical : {false, true}) {
        std::vector<Run> runs;
        runs.reserve(trains);
        for (std::size_t i = 0; i < trains; ++i) runs.emplace_back(stock, wagons, physical);
        // Each its own phase of a 90 s cycle: II, V 5 s, III, II again.
        const auto act = [](const double t, simulation::DriverHandles& d) {
            const double c = std::fmod(t, 90.0);
            d.brake = c < 20.0 ? Handle::running : c < 25.0 ? Handle::service : c < 50.0 ? Handle::lap : Handle::running;
        };
        // Settled in II first (not measured).
        for (int k = 0; k < static_cast<int>(20.0 / simulation::train_step); ++k)
            for (auto& r : runs) r.train->step();
        const int steps = static_cast<int>(seconds / simulation::train_step);
        double spent = 0.0;
        for (int k = 0; k < steps; ++k) {
            const double t = k * simulation::train_step;
            for (std::size_t i = 0; i < runs.size(); ++i) act(t + 90.0 * static_cast<double>(i) / static_cast<double>(runs.size()), *runs[i].driver);
            const auto t0 = std::chrono::steady_clock::now();
            for (auto& r : runs) r.train->step();
            spent += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
        }
        const double cars = static_cast<double>(trains * (wagons + 1));
        per_car[physical ? 1 : 0] = spent / (cars * steps);
        std::size_t braked = 0;
        for (const auto& r : runs) braked += r.train->cars().back().cylinder > 0.3f ? 1 : 0;
        std::cout << (physical ? "physical air:  " : "realistic air: ") << num(per_car[physical ? 1 : 0], 2) << " us per car per step ("
                  << trains << " trains of " << wagons + 1 << " cars, " << steps << " steps of " << simulation::train_step << " s; "
                  << braked << " braked at the end)\n";
    }
    std::cout << "the physical air's own share: about " << num(per_car[1] - per_car[0], 2) << " us per car per step more ("
              << num(per_car[1] / (std::max)(per_car[0], 1e-9), 2) << " times the train's step)\n";
    return 0;
}

// ---- catalogue --------------------------------------------------------------------

std::string read_text(const std::string& file) {
    std::ifstream in(core::utf8_path(file), std::ios::binary);
    if (!in) throw std::runtime_error("no file " + file);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// A device data file's mistakes.
void report(const std::vector<simulation::DeviceDataIssue>& issues) {
    for (const auto& issue : issues) {
        const char* what = issue.kind == simulation::DeviceDataIssue::Kind::syntax       ? ""
                           : issue.kind == simulation::DeviceDataIssue::Kind::unknown    ? "unknown parameter "
                           : issue.kind == simulation::DeviceDataIssue::Kind::not_number ? "needs a number: "
                                                                                          : "needs its members in { }: ";
        std::cerr << issue.file << ", line " << issue.line << ", column " << issue.column << ": " << what << issue.detail << '\n';
    }
}

// `--data <file>` taken out of `args`: the devices with that file's values.
void use_data(std::vector<std::string>& args) {
    const auto at = std::find(args.begin(), args.end(), "--data");
    if (at == args.end() || at + 1 == args.end()) return;
    const std::string file = *(at + 1);
    args.erase(at, at + 2);
    auto set = std::make_shared<pneumatics::DeviceSet>();
    std::vector<simulation::DeviceDataIssue> issues;
    simulation::apply_device_data(read_text(file), file, *set, issues);
    report(issues);
    std::cerr << file << ": " << simulation::changed_device_data(*set).size() << " values differ from the built-in ones\n";
    simulation::set_device_data(std::move(set));
}

int catalogue(const std::vector<std::string>& args) {
    tool::CatalogueOptions options;
    bool markdown = false;
    std::string values, before;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const bool has = i + 1 < args.size();
        if (args[i] == "--realistic") options.realistic = true;
        else if (args[i] == "--markdown") markdown = true;
        else if (args[i] == "--values" && has) values = args[++i];
        else if (args[i] == "--before" && has) before = args[++i];
        else if (args[i] == "--threads" && has) options.threads = static_cast<unsigned>(std::clamp(std::atoi(args[++i].c_str()), 1, 64));
        else if (!args[i].starts_with("-") && options.filter.empty()) options.filter = args[i];
        else {
            std::cerr << "catalogue: unknown argument " << args[i] << '\n';
            return 2;
        }
    }
    const auto old = before.empty() ? std::vector<tool::CatalogueValue>{} : tool::read_catalogue_values(read_text(before));
    const auto t0 = std::chrono::steady_clock::now();
    const auto rows = tool::run_catalogue(options);
    if (rows.empty()) {
        std::cerr << "catalogue: no references under " << options.filter << '\n';
        return 1;
    }
    std::cout << (markdown ? tool::catalogue_markdown(rows, old) : tool::catalogue_text(rows, old));
    std::cerr << num(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), 1) << " s\n";
    if (!values.empty()) {
        std::ofstream out(core::utf8_path(values), std::ios::binary);
        out << tool::catalogue_values(rows);
        if (!out) throw std::runtime_error("not written: " + values);
    }
    // The realistic air has no list of known differences: only shown.
    return options.realistic || std::all_of(rows.begin(), rows.end(), [](const tool::CatalogueRow& r) { return r.good(); }) ? 0 : 1;
}

// ---- describe ---------------------------------------------------------------------

int describe(const std::vector<std::string>& args) {
    std::string prefix, root;
    bool as_json5 = false, only_changed = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--root" && i + 1 < args.size()) root = args[++i];
        else if (args[i] == "--json5") as_json5 = true;
        else if (args[i] == "--changed") only_changed = true;
        else prefix = args[i];
    }
    auto set = std::make_shared<pneumatics::DeviceSet>();
    if (!root.empty()) {
        core::Vfs vfs;
        core::mount_installation(vfs, root, core::load_installation_config(root));
        vfs.build_index();
        auto load = simulation::load_device_data(vfs);
        report(load.issues);
        std::cerr << (load.files.empty() ? std::string("no files in TRAINS/OPENRTS/PNEUMATICS") : "read: " + [&] {
            std::string s;
            for (const auto& f : load.files) s += (s.empty() ? "" : ", ") + f;
            return s;
        }()) << "; " << load.changed.size() << " values differ from the built-in ones\n";
        *set = *load.set;
    }
    if (as_json5) {
        std::cout << simulation::device_data_json5(*set, only_changed);
        return 0;
    }
    const auto changed = simulation::changed_device_data(*set);
    const auto params = pneumatics::parameters(*set);
    std::size_t shown = 0;
    for (const auto& p : params) {
        if (!prefix.empty() && p.key != prefix && !p.key.starts_with(prefix + ".")) continue;
        const bool differs = std::find(changed.begin(), changed.end(), p.key) != changed.end();
        if (only_changed && !differs) continue;
        char value[32];
        std::snprintf(value, sizeof value, "%.6g", p.get());
        std::printf("%c %-40s %12s %-13s class %d  %s\n", differs ? '*' : ' ', p.key.c_str(), value, std::string(p.unit.name).c_str(),
                    static_cast<int>(p.origin), std::string(p.source).c_str());
        ++shown;
    }
    if (shown == 0) {
        std::cerr << "no parameter under " << prefix << " (sections: car, parts, vr483, valve395)\n";
        return 1;
    }
    return 0;
}

} // namespace

int main(int raw_argc, char** raw_argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    const auto args = core::utf8_arguments(raw_argc, raw_argv);
    const auto usage = [] {
        std::cerr << "usage: openrts-pneumatics compare [--scenario service|step|overcharge|emergency|charge|ep|all] [--cars N] [--stock freight|passenger|ep] [--out folder]\n"
                     "       openrts-pneumatics bench [--trains T] [--cars N] [--seconds S] [--stock freight|passenger|ep]\n"
                     "       openrts-pneumatics describe [prefix] [--root <installation>] [--json5] [--changed]\n"
                     "       openrts-pneumatics catalogue [ids] [--realistic] [--markdown] [--values file] [--before file] [--threads N]\n"
                     "       compare, bench and catalogue also take --data <a device data file>\n";
        return 2;
    };
    if (args.size() < 2) return usage();
    std::vector<std::string> rest(args.begin() + 2, args.end());
    try {
        if (args[1] != "describe") use_data(rest);
        if (args[1] == "compare") return compare(rest);
        if (args[1] == "bench") return bench(rest);
        if (args[1] == "describe") return describe(rest);
        if (args[1] == "catalogue") return catalogue(rest);
    } catch (const std::exception& e) {
        std::cerr << "openrts-pneumatics: " << e.what() << '\n';
        return 1;
    }
    return usage();
}
