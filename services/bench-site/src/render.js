// The pages, made on the server: no external files, no trackers, no
// cookies; the only script is the graphs' hover (with the page's nonce).

import { esc, scriptJson } from './html.js';
import { chartSvg, chartLegend, chartTable, chartData, CHART_SCRIPT } from './chart.js';
import { outOfFocusNoted } from './i18n.js';

const STYLE = `
:root{color-scheme:light;--page:#f9f9f9;--surface:#fff;--text:#191919;--text2:#666;--grid:#e7e7e7;--axis:#c2c2c2;--border:rgba(11,11,11,.10);--link:#303f9f;--accent:#3f51b5;--s1:#257de0;--s2:#f47230;--s3:#00b894}
@media (prefers-color-scheme:dark){:root{color-scheme:dark;--page:#0b0b0b;--surface:#191919;--text:#efefef;--text2:#9c9c9c;--grid:#303030;--axis:#474747;--border:rgba(255,255,255,.10);--link:#9fa8da;--accent:#283593;--s1:#338ced;--s2:#e76624;--s3:#00a888}}
*{box-sizing:border-box}
body{margin:0;background:var(--page);color:var(--text);font:15px/1.5 system-ui,-apple-system,"Segoe UI",Roboto,sans-serif}
a{color:var(--link)}
header.top{background:var(--accent);color:#fff}
header.top .in{max-width:1080px;margin:0 auto;padding:10px 16px;display:flex;flex-wrap:wrap;gap:8px 24px;align-items:baseline;justify-content:space-between}
header.top a{color:#fff;text-decoration:none}
header.top .name{font-size:18px;font-weight:600}
header.top .lang{text-decoration:underline}
main{max-width:1080px;margin:0 auto;padding:8px 16px 32px}
h1{font-size:24px;line-height:1.3;margin:16px 0 4px;overflow-wrap:anywhere}
h2{font-size:18px;margin:0 0 8px}
h3{font-size:15px;margin:16px 0 6px}
.sub{color:var(--text2);margin:0 0 12px;overflow-wrap:anywhere}
.card{background:var(--surface);border:1px solid var(--border);border-radius:8px;padding:16px;margin:16px 0}
.grid2{display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:0 16px}
.grid2>.card{margin:16px 0 0}
.tiles{display:flex;flex-wrap:wrap;gap:12px;margin:0 0 8px}
.tile{flex:1 1 130px;padding:8px 12px;border:1px solid var(--border);border-radius:8px;background:var(--surface)}
.tile .label{color:var(--text2);font-size:13px}
.tile .value{font-size:28px;font-weight:600;line-height:1.2}
.tile .unit{font-size:14px;font-weight:400;color:var(--text2)}
.bound{margin:8px 0 0}
.note{color:var(--text2);font-size:13px}
dl.kv{display:grid;grid-template-columns:minmax(120px,max-content) 1fr;gap:2px 16px;margin:0}
dl.kv dt{color:var(--text2)}
dl.kv dd{margin:0;overflow-wrap:anywhere}
.scroll{overflow-x:auto}
table{border-collapse:collapse;width:100%}
th,td{padding:4px 8px;text-align:left;border-bottom:1px solid var(--grid);vertical-align:top}
th{color:var(--text2);font-weight:600;font-size:13px}
td.num,th.num{text-align:right;font-variant-numeric:tabular-nums;white-space:nowrap}
td.wrap{overflow-wrap:anywhere;min-width:10em}
.chart{position:relative;overflow-x:auto}
.chart svg{display:block;width:100%;min-width:720px;height:auto;outline-offset:2px}
.chart svg text{font:13px system-ui,-apple-system,"Segoe UI",Roboto,sans-serif;fill:var(--text2)}
.chart svg .num{font-variant-numeric:tabular-nums}
.chart .grid{stroke:var(--grid);stroke-width:1}
.chart .base,.chart .tick{stroke:var(--axis);stroke-width:1}
.chart .ref{stroke:var(--text2);stroke-width:1.5;stroke-dasharray:6 4}
.chart .band{fill:var(--s1);fill-opacity:.16;stroke:none}
.chart .line{fill:none;stroke-width:2;stroke-linejoin:round;stroke-linecap:round}
.chart .line.s1{stroke:var(--s1)}.chart .line.s2{stroke:var(--s2)}.chart .line.s3{stroke:var(--s3)}
.chart .loadmark{fill:var(--text2)}
.chart .cross{stroke:var(--text2);stroke-width:1}
.chart .hit{fill:transparent;cursor:crosshair}
.tip{position:absolute;display:none;pointer-events:none;background:var(--surface);color:var(--text);border:1px solid var(--border);border-radius:6px;box-shadow:0 2px 8px rgba(0,0,0,.18);padding:6px 10px;font-size:13px;white-space:nowrap;z-index:2}
.tiphead{color:var(--text2);margin-bottom:2px}
.tiplabel{color:var(--text2)}
ul.legend{list-style:none;display:flex;flex-wrap:wrap;gap:4px 18px;padding:0;margin:0 0 8px;font-size:13px;color:var(--text2)}
.key{display:inline-block;width:16px;height:0;border-top:2px solid;vertical-align:middle;margin-right:6px}
.key.s1{border-color:var(--s1)}.key.s2{border-color:var(--s2)}.key.s3{border-color:var(--s3)}
.key.loadkey{width:6px;height:7px;border:0;background:var(--text2)}
.key.refkey{border-top:2px dashed var(--text2)}
.swatch{display:inline-block;width:12px;height:10px;background:var(--s1);opacity:.25;vertical-align:middle;margin:0 6px 0 -2px}
details.tableview{margin-top:8px}
details.more{margin-top:12px}
details.more>summary{cursor:pointer;color:var(--link);font-weight:600}
details.tableview summary{cursor:pointer;color:var(--link)}
form.filters{display:flex;flex-wrap:wrap;gap:8px 16px;align-items:end;margin:12px 0}
form.filters label{display:flex;flex-direction:column;font-size:13px;color:var(--text2);max-width:100%}
form.filters select{max-width:min(420px,90vw);font:inherit;padding:4px}
form.filters button{font:inherit;padding:5px 14px}
.pages{display:flex;gap:16px;margin:12px 0}
footer{max-width:1080px;margin:0 auto;padding:0 16px 32px;color:var(--text2);font-size:13px}
`;

function langHref(path, query, lang) {
    const params = new URLSearchParams(query);
    if (lang === 'ru') params.delete('lang');
    else params.set('lang', lang);
    const q = params.toString();
    return q ? `${path}?${q}` : path;
}

export function withLang(tr, path, extra = {}) {
    const params = new URLSearchParams();
    for (const [k, v] of Object.entries(extra)) if (v !== undefined && v !== null && v !== '') params.set(k, String(v));
    if (tr.lang === 'en') params.set('lang', 'en');
    const q = params.toString();
    return q ? `${path}?${q}` : path;
}

export function layout({ tr, title, path, query, og, body, nonce, script }) {
    const { t } = tr;
    const other = tr.lang === 'en' ? 'ru' : 'en';
    let meta = '';
    if (og) {
        meta += `<meta name="description" content="${esc(og.description)}">`;
        meta += `<meta property="og:type" content="website"><meta property="og:site_name" content="${esc(t('siteShort'))}">`;
        meta += `<meta property="og:title" content="${esc(og.title)}"><meta property="og:description" content="${esc(og.description)}">`;
        meta += `<meta property="og:url" content="${esc(og.url)}"><meta property="og:locale" content="${tr.lang === 'en' ? 'en_US' : 'ru_RU'}">`;
        meta += `<meta name="twitter:card" content="summary">`;
    }
    return `<!DOCTYPE html>
<html lang="${tr.lang}">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="referrer" content="no-referrer">
<meta name="theme-color" content="#3f51b5">
<title>${esc(title)}</title>
${meta}
<link rel="icon" href="data:,">
<style nonce="${nonce}">${STYLE}</style>
</head>
<body>
<header class="top"><div class="in"><a class="name" href="${esc(withLang(tr, '/'))}">${esc(t('site'))}</a><a class="lang" href="${esc(langHref(path, query, other))}" hreflang="${other}" lang="${other}">${esc(t('language'))}</a></div></header>
<main>
${body}
</main>
<footer><p>${esc(t('privacy'))}</p><p>${esc(t('howTo'))}</p></footer>
${script ? `<script nonce="${nonce}">${script}</script>` : ''}
</body>
</html>`;
}

const dateOf = (seconds) => new Date(seconds * 1000).toISOString().slice(0, 16).replace('T', ' ') + ' UTC';

// What most likely held the frame back (viewer/src/benchmark.cpp's
// benchmark_bound): with the video card's timers the longer of the two,
// else the video card when the wait took more than a quarter of the frame.
function bound(summary) {
    if (summary.fps <= 0) return null;
    if (summary.gpu_ms > 0) return summary.gpu_ms >= summary.cpu_ms ? 'gpu' : 'cpu';
    return summary.wait_ms > 0.25 * (1000 / summary.fps) ? 'gpu' : 'cpu';
}

// The processor and the video card by turns (2026-12-23): the frame about
// their two times added up (within 15 %) and half as long again as the
// longer of them, where they would overlap (a frame about as long as the
// longer). Seen on one computer in all its parts: something there makes
// the processor wait for the video card each frame (a driver's setting, its
// way of showing the window). Not without the card's timers; a frame held
// to the monitor is far longer than the two (the game's own note).
export function byTurns(summary) {
    if (!(summary.fps > 0) || !(summary.gpu_ms > 0) || !(summary.cpu_ms > 0)) return false;
    const frame = 1000 / summary.fps;
    const sum = summary.cpu_ms + summary.gpu_ms;
    return frame >= 1.5 * Math.max(summary.cpu_ms, summary.gpu_ms) && frame >= 0.85 * sum && frame <= 1.15 * sum;
}

function tiles(tr, s) {
    const { t, num } = tr;
    const tile = (label, value, unit = '') =>
        `<div class="tile"><div class="label">${esc(label)}</div><div class="value">${esc(value)}${unit ? ` <span class="unit">${esc(unit)}</span>` : ''}</div></div>`;
    const ms = tr.lang === 'en' ? 'ms' : 'мс';
    return `<div class="tiles">${tile(t('fps'), num(s.fps))}${tile(t('low1'), num(s.low1))}${tile(t('low01'), num(s.low01))}${tile(t('p99'), num(s.p99_ms, 1), ms)}</div>`;
}

function kv(rows) {
    return `<dl class="kv">${rows.filter(Boolean).map(([k, v]) => `<dt>${esc(k)}</dt><dd>${esc(v)}</dd>`).join('')}</dl>`;
}

function partBlock(tr, page, s, index, full) {
    const { t, num } = tr;
    const sm = s.summary;
    const b = bound(sm);
    let html = '';
    const label = tr.part(s.settings);
    if (full) html += `<section class="card" id="part-${esc(s.segment)}"><h2>${esc(label)}</h2>`;
    else html += '<section class="card">';
    html += tiles(tr, sm);
    if (byTurns(sm)) html += `<p class="bound"><strong>${esc(t('byTurns', num(1000 / sm.fps, 1), num(sm.cpu_ms, 1), num(sm.gpu_ms, 1)))}</strong></p>`;
    else if (b) html += `<p class="bound"><strong>${esc(t(b === 'gpu' ? 'boundGpu' : 'boundCpu'))}</strong> <span class="note">(${esc(t('boundNote'))})</span></p>`;
    if (sm.background_s >= 1 && !outOfFocusNoted(s.notes)) html += `<p class="bound">${esc(t('background', num(sm.background_s)))}</p>`;
    for (const note of s.notes) html += `<p class="bound">${esc(tr.note(note))}</p>`;
    // The full benchmark's part: its graph in the same card (the parts one
    // under the other, each its own scale), the details folded.
    if (!full) html += `</section><section class="card"><h2>${esc(t('graph'))}</h2>`;
    else html += `<h3>${esc(t('graph'))}</h3>`;
    html += chartLegend(tr);
    html += `<div class="chart">${chartSvg(tr, s.graph, index, label)}<div class="tip" role="presentation"></div></div>`;
    html += `<p class="note">${esc(t('graphNote', num(s.graph.slice, s.graph.slice === 0.25 ? 2 : s.graph.slice < 1 ? 1 : 0), num(s.graph.top, s.graph.top < 10 ? 1 : 0)))}${full ? ' ' + esc(t('graphScaleOwn')) : ''}</p>`;
    html += chartTable(tr, s.graph);
    if (!full) html += '</section>';

    // The frame, the settings, the passes, the draws, the loading, the memory.
    const ms = (x, d = 1) => t('ms', num(x, d));
    const frame = kv([
        [t('p50'), ms(sm.p50_ms, 2)],
        [t('p95'), ms(sm.p95_ms, 2)],
        [t('p99'), ms(sm.p99_ms, 2)],
        [t('worst'), ms(sm.worst_ms, 2)],
        [t('tableFrames'), `${num(sm.frames)} · ${t('sec', num(sm.seconds, 1))}`],
        [t('cpuFrame'), `${ms(sm.cpu_ms, 2)} (${t('update')} ${ms(sm.update_ms, 2)})`],
        // Its stages, the longest first (0.05 ms and more).
        s.cpu_stages
            ? [t('cpuStages'), Object.entries(s.cpu_stages).filter(([, v]) => v >= 0.05).sort((a, b) => b[1] - a[1])
                  .map(([name, v]) => `${tr.stage(name)} ${num(v, 2)}`).join(' · ') || '–']
            : null,
        [t('wait'), ms(sm.wait_ms, 2)],
        [t('gpuFrame'), sm.gpu_ms > 0 ? ms(sm.gpu_ms, 2) : t('gpuNotTimed')],
    ]);
    const st = s.settings;
    const settings = kv([
        [t('resolution'), `${st.width}×${st.height}`],
        [t('window'), tr.windowName(st.window)],
        [t('renderer'), st.renderer === 'new' ? t('newRenderer') : t('rtsRenderer')],
        [t('preset'), tr.preset(st.preset)],
        [t('aa'), tr.aa(st.aa)],
        [t('hdr'), st.hdr ? t('yes') : t('no')],
        [t('grass'), st.grass ? t('yes') : t('no')],
        [t('drawDistance'), `${num(st.draw_distance)} ${tr.lang === 'en' ? 'm' : 'м'}`],
        full ? [t('settle'), s.settle.timed_out ? t('settleCut', num(s.settle.seconds, 1)) : t('sec', num(s.settle.seconds, 1))] : null,
    ]);
    let details = `<div class="grid2"><section class="card"><h2>${esc(t('frameTitle'))}</h2>${frame}</section><section class="card"><h2>${esc(t('settings'))}</h2>${settings}</section></div>`;

    let passes;
    if (s.gpu_timers && s.passes.length) {
        passes = `<p class="note">${esc(t('passesNote'))}</p><div class="scroll"><table><thead><tr><th>${esc(t('pass'))}</th><th class="num">${esc(t('mean'))}</th><th class="num">${esc(t('p95short'))}</th></tr></thead><tbody>` +
            s.passes.map((p) => `<tr><td class="wrap">${esc(tr.pass(p.name))}</td><td class="num">${esc(ms(p.mean_ms, 3))}</td><td class="num">${esc(ms(p.p95_ms, 3))}</td></tr>`).join('') +
            '</tbody></table></div>';
    } else {
        passes = `<p>${esc(t('noPasses'))}</p>`;
    }
    const d = s.draws;
    const l = s.loading;
    const mb = (bytes) => t('mb', num(bytes / 1048576, 1));
    const drawsKv = kv([
        [t('drawsMean'), `${num(d.draws)} (${t('drawsMax')} ${num(d.draws_max)})`],
        [t('dispatches'), `${num(d.dispatches)} (${t('drawsMax')} ${num(d.dispatches_max)})`],
    ]);
    const loading = l.frames > 0
        ? kv([
            [t('textures'), `${num(l.textures)} · ${mb(l.texture_bytes)}`],
            [t('models'), `${num(l.models)} · ${mb(l.model_bytes)}`],
            [t('pipelines'), num(l.pipelines)],
            [t('shaders'), num(l.shaders)],
            [t('compile'), `${ms(l.compile_ms, 1)} (${t('compileLongest')} ${ms(l.compile_longest_ms, 1)})`],
            [t('loadingFrames'), num(l.frames)],
        ])
        : `<p>${esc(t('loadingNone'))}</p>`;
    const gb = (mbValue) => t('gb', num(mbValue / 1024, 1));
    const memory = kv([
        [t('loadTime'), t('sec', num(sm.load_s, 1))],
        [t('peakCommit'), gb(sm.peak_commit_mb)],
        [t('peakWorkingSet'), gb(sm.peak_working_set_mb)],
        [t('vramPeak'), page.computer.vram_mb > 0 ? `${gb(sm.vram_peak_mb)} / ${gb(page.computer.vram_mb)}` : gb(sm.vram_peak_mb)],
    ]);
    details += `<div class="grid2"><section class="card"><h2>${esc(t('passes'))}</h2>${passes}</section>` +
        `<section class="card"><h2>${esc(t('draws'))}</h2>${drawsKv}<h3>${esc(t('loading'))}</h3>${loading}<h3>${esc(t('memory'))}</h3>${memory}</section></div>`;
    if (full) html += `<details class="more"><summary>${esc(t('partDetails'))}</summary>${details}</details></section>`;
    else html += details;
    return html;
}

function partsTable(tr, page) {
    const { t, num } = tr;
    const rows = page.segments.map((s) => {
        const sm = s.summary;
        const top = s.gpu_timers && s.passes.length ? `${tr.pass(s.passes[0].name)}, ${t('ms', num(s.passes[0].mean_ms, 1))}` : '–';
        return `<tr><td><a href="#part-${esc(s.segment)}">${esc(tr.part(s.settings))}</a></td><td class="num">${esc(num(sm.fps))}</td><td class="num">${esc(num(sm.low1))}</td>` +
            `<td class="num">${esc(num(sm.low01))}</td><td class="num">${esc(num(sm.p99_ms, 1))}</td><td class="num">${esc(num(sm.cpu_ms, 1))}</td>` +
            `<td class="num">${sm.gpu_ms > 0 ? esc(num(sm.gpu_ms, 1)) : '–'}</td><td class="num">${esc(t('gb', num(sm.vram_peak_mb / 1024, 1)))}</td><td class="wrap">${esc(top)}</td></tr>`;
    });
    const ms = tr.lang === 'en' ? 'ms' : 'мс';
    return `<section class="card"><h2>${esc(t('parts'))}</h2><div class="scroll"><table><thead><tr><th>${esc(t('part'))}</th><th class="num">FPS</th><th class="num">${esc(t('low1'))}</th>` +
        `<th class="num">${esc(t('low01'))}</th><th class="num">P99, ${ms}</th><th class="num">${esc(t('cpuFrame'))}, ${ms}</th><th class="num">${esc(t('gpuFrame'))}, ${ms}</th>` +
        `<th class="num">${esc(t('vramPeak'))}</th><th>${esc(t('costliest'))}</th></tr></thead><tbody>${rows.join('')}</tbody></table></div></section>`;
}

// A PCI id as the tables write it: "10DE".
const hex4 = (id) => id.toString(16).toUpperCase().padStart(4, '0');

function computerCard(tr, c) {
    const { t, num } = tr;
    return `<section class="card"><h2>${esc(t('computer'))}</h2>${kv([
        [t('processor'), c.cpu],
        c.cpu_vendor ? [t('cpuId'), t('cpuIdValue', c.cpu_vendor, c.cpu_family, c.cpu_model, c.cpu_stepping)] : null,
        [t('threads'), num(c.processors)],
        [t('ram'), t('gb', num(c.ram_mb / 1024, 0))],
        [t('os'), c.os],
        [t('videoCard'), c.gpu],
        c.refresh_hz ? [t('monitor'), t('hz', num(c.refresh_hz))] : null,
        c.gpu_vendor_id ? [t('pciId'), `${hex4(c.gpu_vendor_id)}:${hex4(c.gpu_device_id)}`] : null,
        [t('api'), c.api],
        [t('driver'), c.driver],
        [t('vram'), c.vram_mb > 0 ? t('gb', num(c.vram_mb / 1024, 1)) : '–'],
        [t('vramBudget'), c.vram_budget_mb > 0 ? t('gb', num(c.vram_budget_mb / 1024, 1)) : '–'],
    ])}</section>`;
}

// The headline for previews (Discord, other sites): the card, the FPS.
export function headline(tr, page, nick) {
    const { t, num } = tr;
    const first = page.segments[0];
    const title = `openRTS ${page.version} · ${page.computer.gpu} · ${page.kind === 'full' ? t('fullBenchmark') : `${num(first.summary.fps)} FPS`}`;
    let description;
    if (page.kind === 'full') {
        description = t('ogFull', page.segments.map((s) => `${tr.part(s.settings)} ${num(s.summary.fps)}`).join(' · ') + ' FPS');
    } else {
        const st = first.settings;
        description = t('ogNormal', num(first.summary.low1), num(first.summary.low01), `${st.width}×${st.height}, ${tr.part(st)}`);
    }
    description += ` · ${page.computer.cpu}`;
    if (nick) description += ` · ${t('by', nick)}`;
    return { title, description };
}

export function resultPage({ tr, page, row, origin, path, query, nonce }) {
    const { t, num } = tr;
    const full = page.kind === 'full';
    const sceneName = tr.scene(page.scene);
    const title = t(full ? 'fullBenchmarkTitle' : 'benchmarkTitle', sceneName);
    const sub = [
        `openRTS ${page.version}`,
        full ? t('partsOf', page.segments.length, page.measure_s) : t('measure', page.measure_s),
        t('runAt', page.date),
        t('uploaded', dateOf(row.created_at)),
        row.nick ? t('by', row.nick) : null,
    ].filter(Boolean).join(' · ');
    let body = `<h1>${esc(title)}</h1><p class="sub">${esc(sub)}</p>`;
    body += `<p class="sub">${esc(page.computer.gpu)} · ${esc(page.computer.cpu)} · ${esc(`${page.segments[0].settings.width}×${page.segments[0].settings.height}`)}</p>`;
    // Most parts by turns: said once at the top, with what to check.
    const timed = page.segments.filter((s) => s.summary.gpu_ms > 0);
    if (timed.length > 0 && timed.filter((s) => byTurns(s.summary)).length * 2 > timed.length)
        body += `<p class="bound"><strong>${esc(t('byTurnsRun'))}</strong></p>`;
    if (full) body += partsTable(tr, page);
    page.segments.forEach((s, i) => {
        body += partBlock(tr, page, s, i, full);
    });
    body += computerCard(tr, page.computer);
    const raw = `/r/${row.id}.json`;
    body += `<section class="card"><p><a href="${esc(raw)}">${esc(t('raw'))}</a> <span class="note">(${esc(t('rawNote'))})</span></p><p class="note">${esc(t('deleteNote'))}</p>` +
        `<p><a href="${esc(withLang(tr, '/'))}">${esc(t('back'))}</a></p></section>`;
    // The graphs' data and words for the hover script.
    const words = {
        lang: tr.lang,
        seconds: t('tipSeconds', '{0}', '{1}'),
        frames: t('tipFrames') + ':',
        load: t('tipLoad') + ':',
        ms: t('ms', '{0}'),
        frame: t('tipFrame'),
        range: t('tipRange', '{0}', '{1}'),
        cpu: t('tipCpu'),
        gpu: t('tipGpu'),
    };
    body += `<script type="application/json" id="graph-data">${scriptJson(page.segments.map((s) => chartData(s.graph)))}</script>`;
    body += `<script type="application/json" id="graph-words">${scriptJson(words)}</script>`;
    const head = headline(tr, page, row.nick);
    return layout({
        tr,
        title: `${head.title} · ${t('siteShort')}`,
        path,
        query,
        og: { ...head, url: `${origin}/r/${row.id}${tr.lang === 'en' ? '?lang=en' : ''}` },
        body,
        nonce,
        script: CHART_SCRIPT,
    });
}

export function listPage({ tr, rows, page, filters, options, hasMore, path, query, nonce, origin }) {
    const { t, num } = tr;
    let body = `<h1>${esc(t('latest'))}</h1>`;
    const select = (name, label, values, chosen) => {
        let html = `<label>${esc(label)}<select name="${name}"><option value="">${esc(t('filterAll'))}</option>`;
        for (const v of values) html += `<option value="${esc(v.value)}"${v.value === chosen ? ' selected' : ''}>${esc(v.value)} (${v.n})</option>`;
        return `${html}</select></label>`;
    };
    body += `<form class="filters" method="get" action="/">${select('gpu', t('filterGpu'), options.gpus, filters.gpu)}${select('version', t('filterVersion'), options.versions, filters.version)}` +
        `${tr.lang === 'en' ? '<input type="hidden" name="lang" value="en">' : ''}<button type="submit">${esc(t('filterShow'))}</button></form>`;
    if (!rows.length) {
        body += `<section class="card"><p>${esc(t('none'))}</p></section>`;
    } else {
        const ms = rows.map((r) => {
            const what = r.kind === 'full' ? t('fullBenchmark') : tr.part({ renderer: r.renderer, preset: r.preset });
            const fps = r.kind === 'full' ? t('fullRange', num(r.fps), num(r.fps_high)) : num(r.fps);
            return `<tr><td class="num"><a href="${esc(withLang(tr, `/r/${r.id}`))}">${esc(dateOf(r.created_at).slice(0, 16))}</a></td><td class="wrap">${esc(r.nick || '–')}</td>` +
                `<td class="wrap">${esc(r.gpu)}</td><td class="wrap">${esc(r.cpu)}</td><td class="num">${esc(`${r.width}×${r.height}`)}</td><td>${esc(what)}</td>` +
                `<td class="num">${esc(fps)}</td><td class="num">${esc(r.kind === 'full' ? '–' : num(r.low1))}</td><td class="num">${esc(r.version)}</td></tr>`;
        });
        body += `<section class="card"><div class="scroll"><table><thead><tr><th>${esc(t('colWhen'))}</th><th>${esc(t('colNick'))}</th><th>${esc(t('colGpu'))}</th>` +
            `<th>${esc(t('colCpu'))}</th><th class="num">${esc(t('colResolution'))}</th><th>${esc(t('colWhat'))}</th><th class="num">${esc(t('colFps'))}</th>` +
            `<th class="num">${esc(t('colLow1'))}</th><th class="num">${esc(t('colVersion'))}</th></tr></thead><tbody>${ms.join('')}</tbody></table></div></section>`;
    }
    const nav = [];
    if (page > 1) nav.push(`<a href="${esc(withLang(tr, '/', { ...filters, page: page - 1 > 1 ? page - 1 : '' }))}">${esc(t('newer'))}</a>`);
    if (hasMore) nav.push(`<a href="${esc(withLang(tr, '/', { ...filters, page: page + 1 }))}">${esc(t('older'))}</a>`);
    if (nav.length) body += `<nav class="pages">${nav.join('')}</nav>`;
    return layout({
        tr,
        title: t('site'),
        path,
        query,
        og: { title: t('site'), description: t('howTo'), url: `${origin}/` },
        body,
        nonce,
    });
}

export function notFoundPage({ tr, path, query, nonce }) {
    const { t } = tr;
    const body = `<h1>${esc(t('notFound'))}</h1><section class="card"><p>${esc(t('notFoundText'))}</p><p><a href="${esc(withLang(tr, '/'))}">${esc(t('back'))}</a></p></section>`;
    return layout({ tr, title: `${t('notFound')} · ${t('siteShort')}`, path, query, body, nonce });
}
