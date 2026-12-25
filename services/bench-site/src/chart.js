// The frame times' graph as inline SVG (made on the server), its legend,
// its table view and the hover script (one per page). One axis: every
// series is milliseconds of a frame. The frame's mean as a line with the
// band from the fastest to the slowest frame of each column (series 1,
// blue), the processor's mean (series 2, orange), the video card's
// (series 3, aqua); the frames that uploaded or compiled something as
// ticks under the axis (secondary ink); 60 FPS as a dashed reference line.
// Colours: the dataviz reference palette's first three slots (validated
// all-pairs, light and dark); the light ones under 3:1 have their relief
// in the legend, the tooltip and the table view.

import { esc } from './html.js';

const VIEW_W = 960;
const VIEW_H = 300;
const LEFT = 52;
const RIGHT = 100;
const TOP = 26;
const BOTTOM = 46;
const PLOT_W = VIEW_W - LEFT - RIGHT;
const PLOT_H = VIEW_H - TOP - BOTTOM;

const f1 = (x) => Math.round(x * 10) / 10;

// The seconds' marks: every 5, 10, 20, 30 or 60 s (as the game's graph).
function secondsStep(seconds) {
    for (const step of [5, 10, 20, 30, 60]) if (seconds / step <= 10) return step;
    return 120;
}

// A line through the columns' centres, broken where a column has none.
function linePath(values, x, y) {
    let d = '';
    let open = false;
    values.forEach((v, c) => {
        if (v === null || v === undefined) {
            open = false;
            return;
        }
        d += `${open ? 'L' : 'M'}${f1(x(c))} ${f1(y(v))}`;
        open = true;
    });
    return d;
}

// The band: each column's fastest to slowest frame, a step a column.
function bandPath(lo, hi, x0, x1, y) {
    let d = '';
    let run = [];
    const flush = () => {
        if (!run.length) return;
        let top = '';
        let bottom = '';
        run.forEach((c, i) => {
            top += `${i ? 'L' : 'M'}${f1(x0(c))} ${f1(y(hi[c]))}L${f1(x1(c))} ${f1(y(hi[c]))}`;
        });
        for (let i = run.length - 1; i >= 0; --i) {
            const c = run[i];
            bottom += `L${f1(x1(c))} ${f1(y(lo[c]))}L${f1(x0(c))} ${f1(y(lo[c]))}`;
        }
        d += `${top}${bottom}Z`;
        run = [];
    };
    lo.forEach((v, c) => {
        if (v === null) flush();
        else run.push(c);
    });
    flush();
    return d;
}

// One part's graph: the SVG, the hover's targets, the legend above it is
// the page's (one for all the graphs).
export function chartSvg(tr, graph, index, title) {
    const { t, num } = tr;
    const columns = graph.n.length;
    const span = columns * graph.slice;
    const top = graph.top;
    const x = (c) => LEFT + ((c + 0.5) * graph.slice / span) * PLOT_W;
    const x0 = (c) => LEFT + ((c * graph.slice) / span) * PLOT_W;
    const x1 = (c) => LEFT + (((c + 1) * graph.slice) / span) * PLOT_W;
    const y = (ms) => TOP + PLOT_H - (Math.min(Math.max(ms, 0), top) / top) * PLOT_H;
    const bottom = TOP + PLOT_H;
    let svg = `<svg viewBox="0 0 ${VIEW_W} ${VIEW_H}" role="img" tabindex="0" aria-label="${esc(t('chartLabel', title))}" data-graph="${index}" data-left="${LEFT}" data-width="${PLOT_W}" data-top="${TOP}" data-height="${PLOT_H}" data-view="${VIEW_W}">`;
    // The scale's hairlines and numbers (ms), the unit over them.
    svg += `<text class="ax" x="${LEFT - 8}" y="${TOP - 14}" text-anchor="end">${esc(t('ms', '').trim())}</text>`;
    for (let ms = 0; ms <= top + 1e-6; ms += graph.step) {
        const yy = f1(y(ms));
        svg += `<line class="${ms === 0 ? 'base' : 'grid'}" x1="${LEFT}" x2="${LEFT + PLOT_W}" y1="${yy}" y2="${yy}"/>`;
        svg += `<text class="ax num" x="${LEFT - 8}" y="${yy + 4}" text-anchor="end">${esc(num(ms, graph.step < 1 ? 1 : 0))}</text>`;
    }
    // The seconds under the axis.
    const step = secondsStep(graph.seconds);
    for (let s = 0; s <= span + 1e-6; s += step) {
        const xx = f1(LEFT + (s / span) * PLOT_W);
        svg += `<line class="tick" x1="${xx}" x2="${xx}" y1="${bottom}" y2="${bottom + 5}"/>`;
        svg += `<text class="ax num" x="${xx}" y="${bottom + 30}" text-anchor="middle">${esc(t('sec', num(s)))}</text>`;
    }
    // 60 FPS where it is in the scale: dashed, named at its end.
    const sixty = 1000 / 60;
    if (sixty < top) {
        const yy = f1(y(sixty));
        svg += `<line class="ref" x1="${LEFT}" x2="${LEFT + PLOT_W}" y1="${yy}" y2="${yy}"/>`;
        svg += `<text class="ax" x="${LEFT + PLOT_W + 6}" y="${yy - 2}">60 FPS</text>`;
        svg += `<text class="ax num" x="${LEFT + PLOT_W + 6}" y="${yy + 13}">${esc(t('ms', num(sixty, 1)))}</text>`;
    }
    // The band, then the lines: the video card, the processor, the frame on top.
    svg += `<path class="band" d="${bandPath(graph.lo, graph.hi, x0, x1, y)}"/>`;
    svg += `<path class="line s3" d="${linePath(graph.gpu, x, y)}"/>`;
    svg += `<path class="line s2" d="${linePath(graph.cpu, x, y)}"/>`;
    svg += `<path class="line s1" d="${linePath(graph.mean, x, y)}"/>`;
    // The frames with loading: a tick a column under the axis.
    graph.load.forEach((n, c) => {
        if (!n) return;
        const w = Math.max(2, x1(c) - x0(c) - 1);
        svg += `<rect class="loadmark" x="${f1(x0(c))}" y="${bottom + 8}" width="${f1(w)}" height="7"/>`;
    });
    // The hover: a crosshair and a target as big as the plot.
    svg += `<line class="cross" x1="0" x2="0" y1="${TOP}" y2="${bottom}" visibility="hidden"/>`;
    svg += `<rect class="hit" x="${LEFT}" y="${TOP}" width="${PLOT_W}" height="${PLOT_H + 20}"/>`;
    svg += '</svg>';
    return svg;
}

// The legend: line keys for the lines, a swatch for the band, a tick for
// the loading marks, a dashed key for 60 FPS. Text in text inks.
export function chartLegend(tr) {
    const { t } = tr;
    return `<ul class="legend">
<li><span class="key s1"></span><span class="swatch"></span>${esc(t('legendFrame'))}</li>
<li><span class="key s2"></span>${esc(t('legendCpu'))}</li>
<li><span class="key s3"></span>${esc(t('legendGpu'))}</li>
<li><span class="key loadkey"></span>${esc(t('legendLoad'))}</li>
<li><span class="key refkey"></span>${esc(t('legend60'))}</li>
</ul>`;
}

// The table view: a row a second (a row a column where a column is longer).
export function chartTable(tr, graph) {
    const { t, num } = tr;
    const per = graph.slice <= 1 ? Math.round(1 / graph.slice) : 1;
    const rows = [];
    for (let c = 0; c < graph.n.length; c += per) {
        let n = 0, sum = 0, cpu = 0, gpu = 0, gn = 0, load = 0, lo = Infinity, hi = 0;
        for (let k = c; k < Math.min(c + per, graph.n.length); ++k) {
            const count = graph.n[k];
            if (!count) continue;
            n += count;
            sum += graph.mean[k] * count;
            cpu += graph.cpu[k] * count;
            if (graph.gn[k]) {
                gpu += graph.gpu[k] * graph.gn[k];
                gn += graph.gn[k];
            }
            load += graph.load[k];
            lo = Math.min(lo, graph.lo[k]);
            hi = Math.max(hi, graph.hi[k]);
        }
        const from = c * graph.slice;
        const to = Math.min((c + per) * graph.slice, graph.seconds);
        rows.push(`<tr><td class="num">${esc(t('tipSeconds', num(from, from % 1 ? 2 : 0), num(to, to % 1 ? 2 : 0)))}</td><td class="num">${n}</td>` +
            `<td class="num">${n ? esc(num(sum / n, 2)) : '–'}</td><td class="num">${n ? esc(`${num(lo, 2)}–${num(hi, 2)}`) : '–'}</td>` +
            `<td class="num">${n ? esc(num(cpu / n, 2)) : '–'}</td><td class="num">${gn ? esc(num(gpu / gn, 2)) : '–'}</td><td class="num">${load || ''}</td></tr>`);
    }
    return `<details class="tableview"><summary>${esc(t('tableView'))}</summary><div class="scroll"><table>
<thead><tr><th>${esc(t('tableSecond'))}</th><th class="num">${esc(t('tableFrames'))}</th><th class="num">${esc(t('tableMean'))}</th><th class="num">${esc(t('tableRange'))}</th><th class="num">${esc(t('tableCpu'))}</th><th class="num">${esc(t('tableGpu'))}</th><th class="num">${esc(t('tableLoad'))}</th></tr></thead>
<tbody>${rows.join('')}</tbody></table></div></details>`;
}

// What the hover script needs of each graph (the columns only).
export function chartData(graph) {
    return { slice: graph.slice, seconds: graph.seconds, n: graph.n, lo: graph.lo, hi: graph.hi, mean: graph.mean, cpu: graph.cpu, gpu: graph.gpu, load: graph.load };
}

// The hover: the crosshair snaps to the nearest column, one tooltip lists
// every series there (values first, labels after); the arrows move it when
// the graph has the keyboard's focus. Text set with textContent only.
export const CHART_SCRIPT = `
(() => {
  const data = JSON.parse(document.getElementById('graph-data').textContent);
  const words = JSON.parse(document.getElementById('graph-words').textContent);
  const num = (x, d) => {
    let s = x.toFixed(d);
    if (words.lang !== 'en') s = s.replace('.', ',');
    return s;
  };
  const row = (tip, cls, value, label) => {
    const r = document.createElement('div');
    r.className = 'tiprow';
    if (cls) { const k = document.createElement('span'); k.className = 'key ' + cls; r.appendChild(k); }
    const v = document.createElement('strong'); v.textContent = value; r.appendChild(v);
    const l = document.createElement('span'); l.className = 'tiplabel'; l.textContent = ' ' + label; r.appendChild(l);
    tip.appendChild(r);
  };
  for (const svg of document.querySelectorAll('svg[data-graph]')) {
    const g = data[Number(svg.dataset.graph)];
    const wrap = svg.closest('.chart');
    const tip = wrap.querySelector('.tip');
    const cross = svg.querySelector('.cross');
    const left = Number(svg.dataset.left), width = Number(svg.dataset.width), view = Number(svg.dataset.view);
    const columns = g.n.length;
    let current = -1;
    const show = (c) => {
      c = Math.max(0, Math.min(columns - 1, c));
      current = c;
      const cx = left + (c + 0.5) / columns * width;
      cross.setAttribute('x1', cx); cross.setAttribute('x2', cx); cross.setAttribute('visibility', 'visible');
      tip.textContent = '';
      const from = c * g.slice, to = Math.min((c + 1) * g.slice, g.seconds);
      const head = document.createElement('div');
      head.className = 'tiphead';
      let text = words.seconds.replace('{0}', num(from, 2)).replace('{1}', num(to, 2)) + ' · ' + words.frames + ' ' + g.n[c];
      if (g.load[c]) text += ' · ' + words.load + ' ' + g.load[c];
      head.textContent = text;
      tip.appendChild(head);
      if (g.n[c]) {
        row(tip, 's1', words.ms.replace('{0}', num(g.mean[c], 2)), words.frame + ' (' + words.range.replace('{0}', num(g.lo[c], 2)).replace('{1}', num(g.hi[c], 2)) + ')');
        row(tip, 's2', words.ms.replace('{0}', num(g.cpu[c], 2)), words.cpu);
        if (g.gpu[c] !== null) row(tip, 's3', words.ms.replace('{0}', num(g.gpu[c], 2)), words.gpu);
      }
      tip.style.display = 'block';
      const box = svg.getBoundingClientRect(), wbox = wrap.getBoundingClientRect();
      const px = box.left - wbox.left + cx / view * box.width + wrap.scrollLeft;
      const tw = tip.offsetWidth;
      const room = wrap.clientWidth + wrap.scrollLeft;
      let at = px + 12;
      if (at + tw > room - 4) at = px - tw - 12;
      tip.style.left = Math.max(wrap.scrollLeft + 4, at) + 'px';
      tip.style.top = (box.top - wbox.top + 8) + 'px';
    };
    const hide = () => { tip.style.display = 'none'; cross.setAttribute('visibility', 'hidden'); };
    svg.addEventListener('pointermove', (e) => {
      const box = svg.getBoundingClientRect();
      const vx = (e.clientX - box.left) / box.width * view;
      if (vx < left || vx > left + width) { hide(); return; }
      show(Math.floor((vx - left) / width * columns));
    });
    svg.addEventListener('pointerleave', hide);
    svg.addEventListener('focus', () => show(current < 0 ? columns - 1 : current));
    svg.addEventListener('blur', hide);
    svg.addEventListener('keydown', (e) => {
      if (e.key === 'ArrowLeft') { show(current - 1); e.preventDefault(); }
      else if (e.key === 'ArrowRight') { show(current + 1); e.preventDefault(); }
      else if (e.key === 'Home') { show(0); e.preventDefault(); }
      else if (e.key === 'End') { show(columns - 1); e.preventDefault(); }
      else if (e.key === 'Escape') hide();
    });
  }
})();
`;
