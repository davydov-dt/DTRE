// The site's tests: unit tests of the pure parts, then the whole Worker
// under `wrangler dev --local` (its own fresh local D1 in test/.out, a
// Discord webhook stub on this computer). Nothing reaches Cloudflare or
// Discord. Run: npm test (node 20+).
//
// Covered: an upload (plain and gzip), every validation reject, the size
// cap, the rate limit, the delete, the pages of an ordinary and a full
// result (the real files of 2026-12-20 in test/fixtures, made into the
// game's upload by to-upload.mjs), the raw JSON, the list and its filters,
// the Discord stub's payload and the posts' cap, that no client address is
// in the D1 database or the logs, and the CPU time of the largest upload
// the site takes.

import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import path from 'node:path';
import zlib from 'node:zlib';
import { fileURLToPath } from 'node:url';

import { checkFormat, checkResult, cleanNick, Invalid, LIMITS } from '../src/validate.js';
import { toUpload } from './to-upload.mjs';
import { buildPage, graphScale } from '../src/pagedata.js';
import { discordMessage, postToDiscord, webhookUrl } from '../src/discord.js';
import { outOfFocusNoted, translator } from '../src/i18n.js';
import { esc } from '../src/html.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '..');
const out = path.join(here, '.out');
const wrangler = path.join(root, 'node_modules', 'wrangler', 'bin', 'wrangler.js');

let failures = 0;
let passed = 0;
function check(ok, what) {
    if (ok) {
        ++passed;
    } else {
        ++failures;
        console.log(`FAIL: ${what}`);
    }
}
const section = (name) => console.log(`-- ${name}`);

// The game's result files (openrts-bench/2, every frame) and the uploads
// the game makes of them (openrts-bench-upload/1, the frames in bins).
const normalFileGz = fs.readFileSync(path.join(here, 'fixtures', 'bench-normal.json.gz'));
const fullFileGz = fs.readFileSync(path.join(here, 'fixtures', 'bench-full.json.gz'));
const normalFileText = zlib.gunzipSync(normalFileGz).toString('utf8');
const fullFileText = zlib.gunzipSync(fullFileGz).toString('utf8');
const normalText = JSON.stringify(toUpload(JSON.parse(normalFileText)));
const fullText = JSON.stringify(toUpload(JSON.parse(fullFileText)));
const fullGz = zlib.gzipSync(fullText);
const normal = () => JSON.parse(normalText);
const full = () => JSON.parse(fullText);

// ---------------------------------------------------------------------------
section('unit: validation, the nick, the page data, the Discord message');

check(checkResult(normal()).frames === normal().segments[0].summary.frames, 'the real ordinary result passes');
check(checkResult(full()).frames > 0, 'the real full result passes');
check(cleanNick('  @everyone **bold** [x](http://evil.example) _Vl.ad_ ') === 'everyone bold xhttpevilexample _', 'the nick loses @, markdown, dots and links, cut at 32');
check(cleanNick('@Vl.ad_[x]') === 'Vlad_x', 'a short nick without @, dots, brackets');
check(cleanNick('Влад-2 ') === 'Влад-2', 'a Cyrillic nick stays');
check([...cleanNick('x'.repeat(100))].length === LIMITS.nickChars, 'the nick is cut at 32 characters');
check(cleanNick('\u0000\u200b😀') === '', 'controls and emoji are taken out');
check(graphScale(5.438).top === 8 && graphScale(5.438).step === 2, 'the graph scale as the game\'s');
{
    const page = buildPage(normal());
    const g = page.segments[0].graph;
    check(g.n.reduce((a, b) => a + b, 0) === normal().segments[0].summary.frames, 'the columns hold every frame');
    check(g.n.length <= LIMITS.bins && g.slice === 0.1, 'the bins as the columns (8 s in tenths)');
    check(!('frames' in page.segments[0]) && !('series' in page.segments[0]), 'the page data has no frames');
}
{
    // What the game sends is small, and the site's cap far above it.
    const fullParts = JSON.parse(fullFileText);
    console.log(`   the ordinary file (${normal().measure_s} s) ${normalFileText.length} B -> upload ${normalText.length} B; the full file (${fullParts.segments.length} x ${fullParts.measure_s} s) ${fullFileText.length} B -> upload ${fullText.length} B`);
    check(normalText.length * 5 < normalFileText.length && fullText.length * 5 < fullFileText.length, 'the uploads are a fraction of the files');
    // A full run as the real one: 6 parts of 40 s at 1000 FPS, noisy frames.
    const doc = JSON.parse(fullFileText);
    let seed = 7;
    const noise = () => ((seed = (seed * 1103515245 + 12345) % 2147483648) / 2147483648);
    for (const s of doc.segments) {
        const n = 40000;
        const f = s.frames;
        f.frame_ms = Array.from({ length: n }, () => Math.round((0.6 + noise() * 0.8) * 1000) / 1000);
        f.cpu_ms = f.frame_ms.map((v) => Math.round(v * 0.7 * 1000) / 1000);
        f.gpu_ms = f.frame_ms.map((v, i) => (i % 97 === 0 ? null : Math.round(v * 0.9 * 1000) / 1000));
        f.draws = new Array(n).fill(3000);
        f.dispatches = new Array(n).fill(10);
        f.loading_frames = [5, 6, 7];
        s.loading.frames = 3;
        s.summary.frames = n;
        s.summary.seconds = Math.round(f.frame_ms.reduce((a, b) => a + b, 0)) / 1000;
    }
    const big = JSON.stringify(toUpload(doc));
    console.log(`   a full run of 6 x 40 s at 1000 FPS: the file ${JSON.stringify(doc).length} B -> upload ${big.length} B`);
    check(big.length < 100 * 1024, `a full run of 6 x 40 s at 1000 FPS under 100 KB (${big.length} B)`);
    let error = null;
    try {
        checkResult(JSON.parse(big));
    } catch (e) {
        error = e;
    }
    check(error === null, `it passes the checks (${error && error.message})`);
}
{
    // The CPU time of the largest upload the site takes: 8 parts, as many
    // bins of the longest numbers as fit under the cap, 64 passes and 8
    // notes a part (a free Worker has 10 ms a request).
    const densest = (bins) => {
        const doc = full();
        const proto = doc.segments[0];
        doc.segments = Array.from({ length: LIMITS.segments }, (_, k) => {
            const s = structuredClone(proto);
            s.segment = `part-${k}`;
            s.notes = Array.from({ length: LIMITS.notes }, () => 'n'.repeat(300));
            s.passes = Array.from({ length: LIMITS.passes }, (_, i) => ({
                name: `Pass ${i} `.padEnd(64, 'p'), key: `pass_${i}_`.padEnd(64, 'k'), mean_ms: 99999.99, p95_ms: 99999.99,
            }));
            const fill = (v) => new Array(bins).fill(v);
            s.series = { bin_s: 0.25, frames: fill(25000), min_ms: fill(99999.97), max_ms: fill(99999.99), mean_ms: fill(99999.98),
                cpu_ms: fill(99999.99), gpu_ms: fill(99999.99), gpu_frames: fill(25000), loading: fill(0) };
            s.summary.frames = bins * 25000;
            s.summary.seconds = bins * 0.25;
            s.loading.frames = 0;
            return s;
        });
        return JSON.stringify(doc);
    };
    let bins = LIMITS.bins;
    while (bins > 1 && Buffer.byteLength(densest(bins)) > LIMITS.jsonBytes) --bins;
    const worst = densest(bins);
    const packed = zlib.gzipSync(worst);
    const work = () => {
        const doc = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(zlib.gunzipSync(packed)));
        checkFormat(doc);
        checkResult(doc);
        return JSON.stringify(buildPage(doc)).length;
    };
    for (let i = 0; i < 20; ++i) work();
    const runs = 50;
    const t0 = performance.now();
    for (let i = 0; i < runs; ++i) work();
    const ms = (performance.now() - t0) / runs;
    console.log(`   the largest upload taken: 8 parts x ${bins} bins, ${Buffer.byteLength(worst)} B (gzip ${packed.length} B): ${ms.toFixed(2)} ms in Node`);
    check(ms < 5, `the largest upload's work well under 10 ms (${ms.toFixed(2)} ms)`);
    // The most JSON tokens under the cap (a refused one is parsed first):
    // an array of single digits.
    const head = '{"format":"openrts-bench-upload/1","kind":"normal","x":[';
    const dense = head + '0,'.repeat(Math.floor((LIMITS.jsonBytes - head.length - 3) / 2)) + '0]}';
    const densePacked = zlib.gzipSync(dense);
    const refuse = () => {
        const doc = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(zlib.gunzipSync(densePacked)));
        checkFormat(doc);
        try {
            checkResult(doc);
        } catch {}
    };
    for (let i = 0; i < 20; ++i) refuse();
    const t1 = performance.now();
    for (let i = 0; i < runs; ++i) refuse();
    const denseMs = (performance.now() - t1) / runs;
    console.log(`   the most tokens under the cap (${dense.length} B of single digits), refused: ${denseMs.toFixed(2)} ms in Node`);
    check(denseMs < 5, `the densest JSON's work well under 10 ms (${denseMs.toFixed(2)} ms)`);
}
{
    const message = discordMessage(buildPage(normal()), 'Vl_ad', 'https://bench.openrts.dev/r/2026-12-20-k7x2q');
    check(message.allowed_mentions && Array.isArray(message.allowed_mentions.parse) && message.allowed_mentions.parse.length === 0, 'no pings');
    check(message.content.includes('https://bench.openrts.dev/r/2026-12-20-k7x2q'), 'the link is in the post');
    check(message.content.includes('Vl\\_ad'), 'an underscore in the nick is escaped');
    check(message.content.includes('`NVIDIA GeForce RTX 4070 Ti SUPER`'), 'the card in a code span');
    check(message.content.length < 2000, 'under Discord\'s 2000 characters');
    const fullMessage = discordMessage(buildPage(full()), '', 'https://bench.openrts.dev/r/x');
    check(fullMessage.content.includes('Ваттосжигающие'), 'the full run\'s parts in the post');
}
check(webhookUrl({}) === null, 'no secret: no webhook');
check(webhookUrl({ DISCORD_WEBHOOK: 'http://example.com/hook' }) === null, 'a plain-http webhook elsewhere is refused');
check(webhookUrl({ DISCORD_WEBHOOK: 'https://discord.com/api/webhooks/1/x' }) !== null, 'Discord\'s https webhook is taken');
{
    const realFetch = globalThis.fetch;
    let called = false;
    globalThis.fetch = async () => {
        called = true;
        throw new Error('no');
    };
    await postToDiscord({ DB: null }, 'id', buildPage(normal()), '', 'x');
    globalThis.fetch = realFetch;
    check(!called, 'without the secret nothing is posted');
}
check(esc('<script>"&\'') === '&lt;script&gt;&quot;&amp;&#39;', 'HTML escaping');
check(translator('ru').num(12345.6, 1) === '12\u202f345,6' && translator('en').num(12345.6, 1) === '12,345.6', 'numbers in both languages');
// The game's notes of a part (viewer/src/benchmark.cpp, gpu_busy.cpp): the
// fixed ones and the numbers' ones in Russian, as they are in English.
{
    const ru = translator('ru');
    const en = translator('en');
    const focus = 'The window was out of focus for 12 s of 30 (1500 frames).';
    check(ru.note(focus) === 'Окно было без фокуса 12 с из 30 (кадров: 1500).' && en.note(focus) === focus, 'the out-of-focus numbers in both languages');
    check(ru.note('The window was out of focus in part of the measure: Windows may slow a window in the background.').startsWith('Часть замера окно было без фокуса'),
        'the out-of-focus note in Russian');
    check(ru.note('Other programs on the video card: 40 % on average, 90 % at most, 12 s of 30 above 15 %.').startsWith('Посторонняя нагрузка'),
        'the other programs\' numbers in Russian');
    check(outOfFocusNoted([focus]) && !outOfFocusNoted(['something else']), 'a part noted out of focus');
}
{
    let thrown = null;
    try {
        checkFormat({ format: 'openrts-bench/1' });
    } catch (e) {
        thrown = e;
    }
    check(thrown instanceof Invalid && thrown.field === 'format', 'an older format is named');
    thrown = null;
    try {
        checkFormat(JSON.parse(normalFileText));
    } catch (e) {
        thrown = e;
    }
    check(thrown instanceof Invalid && /openrts-bench-upload\/1/.test(thrown.message), 'the game\'s result file is named and the upload asked for');
}

// ---------------------------------------------------------------------------
// The Discord stub: records the posts, answers like Discord's ?wait=true.

const stub = { posts: [], deletes: [], other: [] };
let nextMessage = 900000000000000000n;
const stubServer = http.createServer((req, res) => {
    let body = '';
    req.on('data', (c) => (body += c));
    req.on('end', () => {
        if (req.method === 'POST' && req.url.startsWith('/api/webhooks/1/stub-token')) {
            const id = String(nextMessage++);
            stub.posts.push({ url: req.url, headers: req.headers, body: JSON.parse(body), id });
            res.writeHead(200, { 'content-type': 'application/json' });
            res.end(JSON.stringify({ id, content: 'ok' }));
        } else if (req.method === 'DELETE') {
            stub.deletes.push(req.url);
            res.writeHead(204);
            res.end();
        } else {
            stub.other.push(`${req.method} ${req.url}`);
            res.writeHead(404);
            res.end();
        }
    });
});
await new Promise((r) => stubServer.listen(0, '127.0.0.1', r));
const stubPort = stubServer.address().port;

// ---------------------------------------------------------------------------
// The Worker under wrangler dev, a fresh local D1.

fs.rmSync(out, { recursive: true, force: true });
fs.mkdirSync(out, { recursive: true });
const state = path.join(out, 'state');
const runWrangler = (args) => spawnSync(process.execPath, [wrangler, ...args], { cwd: root, encoding: 'utf8', env: { ...process.env, WRANGLER_SEND_METRICS: 'false', CI: '1' } });
{
    const r = runWrangler(['d1', 'execute', 'openrts-bench', '--local', '--persist-to', state, '--file', 'schema.sql']);
    if (r.status !== 0) {
        console.log(r.stdout, r.stderr);
        throw new Error('the schema could not be applied');
    }
}
const port = 18787 + Math.floor(Math.random() * 1000);
const devLog = path.join(out, 'dev.log');
const logStream = fs.openSync(devLog, 'w');
const dev = spawn(process.execPath, [wrangler, 'dev', '--local', '--ip', '127.0.0.1', '--port', String(port), '--persist-to', state,
    '--var', `DISCORD_WEBHOOK:http://127.0.0.1:${stubPort}/api/webhooks/1/stub-token`, '--var', 'DISCORD_POSTS_PER_MINUTE:3',
    '--show-interactive-dev-session=false'], { cwd: root, stdio: ['ignore', logStream, logStream], env: { ...process.env, WRANGLER_SEND_METRICS: 'false', CI: '1' } });
const stopDev = () => {
    // The tree this test started (node, then workerd), by its PID.
    if (process.platform === 'win32') spawnSync('taskkill', ['/PID', String(dev.pid), '/T', '/F'], { stdio: 'ignore' });
    else dev.kill('SIGTERM');
};
process.on('exit', stopDev);
const base = `http://127.0.0.1:${port}`;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
for (let i = 0; ; ++i) {
    if (fs.readFileSync(devLog, 'utf8').includes('Ready on')) break;
    if (i > 240) throw new Error('wrangler dev did not start: ' + fs.readFileSync(devLog, 'utf8').slice(-2000));
    await sleep(250);
}

// Each request from its own address (TEST-NET), unless one is given: the
// rate limit counts per address.
let addressNo = 0;
const nextAddress = () => `203.0.113.${(++addressNo % 250) + 1}`;
const used = new Set();
async function post(body, { gz = false, type = 'application/json', nick, address = nextAddress(), encoding } = {}) {
    used.add(address);
    const bytes = typeof body === 'string' ? Buffer.from(body, 'utf8') : body;
    const headers = { 'content-type': type, 'cf-connecting-ip': address };
    if (gz || encoding) headers['content-encoding'] = encoding || 'gzip';
    const response = await fetch(`${base}/api/results${nick !== undefined ? `?nick=${encodeURIComponent(nick)}` : ''}`, { method: 'POST', headers, body: bytes });
    const text = await response.text();
    let json = null;
    try {
        json = JSON.parse(text);
    } catch {}
    return { status: response.status, json, headers: response.headers };
}
const get = async (url, address = nextAddress()) => {
    used.add(address);
    const response = await fetch(`${base}${url}`, { headers: { 'cf-connecting-ip': address } });
    return { status: response.status, text: await response.text(), headers: response.headers };
};

// ---------------------------------------------------------------------------
section('upload: ordinary (plain JSON) and full (gzip)');

const a = await post(normalText, { nick: 'Vlad_test' });
check(a.status === 201, `ordinary upload 201 (got ${a.status} ${JSON.stringify(a.json)})`);
check(/^\d{4}-\d{2}-\d{2}-[0-9a-hjkmnp-tv-z]{5}$/.test(a.json?.id || ''), 'the id: date + 5 base32 characters');
check(a.json?.url === `${base}/r/${a.json?.id}`, 'the url points at the page');
check(typeof a.json?.delete_token === 'string' && a.json.delete_token.length >= 40, 'a delete token');
const b = await post(fullGz, { gz: true });
check(b.status === 201, `full upload (gzip) 201 (got ${b.status} ${JSON.stringify(b.json)})`);
const nasty = full();
nasty.computer.gpu = '<script>alert(1)</script> Radeon';
const c = await post(JSON.stringify(nasty), { nick: '  @everyone **bold** [x](http://evil.example) _Vl.ad_ ' });
check(c.status === 201, 'a result with markup in a name is taken (shown escaped)');

// ---------------------------------------------------------------------------
section('pages');

{
    const page = await get(`/r/${a.json.id}`);
    check(page.status === 200, 'the ordinary page: 200');
    check(page.text.includes('<html lang="ru">') && page.text.includes('Бенчмарк «Успенск: пролёт над станцией»'), 'Russian first');
    check(page.text.includes('>257<') && page.text.includes('>176<') && page.text.includes('>163<'), 'FPS, 1% low, 0.1% low');
    check(page.text.includes('Скорее всего, упирается в видеокарту'), 'what held it back');
    check(page.text.includes('ник: Vlad_test'), 'the nick shown');
    check(page.text.includes('property="og:title"') && /og:title" content="[^"]*RTX 4070 Ti SUPER[^"]*257 FPS/.test(page.text), 'Open Graph headline');
    check((page.text.match(/<svg /g) || []).length === 1, 'one graph');
    check(page.text.includes('Таблица графика') && page.text.includes('основной проход'), 'the table view and the passes in Russian');
    check(page.text.includes('Столбик графика — 0,1 с замера') && page.text.includes('сами кадры остались на компьютере игрока'), 'the page says the graph is binned');
    check(!/\ssrc=/.test(page.text), 'nothing loaded from anywhere (no src=)');
    check([...page.text.matchAll(/href="([^"]*)"/g)].every((m) => /^(\/|#|data:)/.test(m[1])), 'links only to the site itself');
    const csp = page.headers.get('content-security-policy') || '';
    check(csp.includes("default-src 'none'") && /script-src 'nonce-[A-Za-z0-9_-]+'/.test(csp), 'CSP with a nonce');
    check(!page.headers.get('set-cookie'), 'no cookies');
    const en = await get(`/r/${a.json.id}?lang=en`);
    check(en.text.includes('<html lang="en">') && en.text.includes('Benchmark &quot;Uspensk: a flight over the station&quot;') && en.text.includes('main pass'), 'English with ?lang=en');
}
{
    const page = await get(`/r/${b.json.id}`);
    check(page.status === 200, 'the full page: 200');
    check(page.text.includes('Полный бенчмарк «Успенск: пролёт над станцией»'), 'the full page\'s title');
    check((page.text.match(/<svg /g) || []).length === 6, 'six graphs, a part each');
    check(page.text.includes('новый рендер, Ваттосжигающие') && page.text.includes('рендер RTS'), 'the parts named');
    check(page.text.includes('обрезано: загрузка ещё шла'), 'a part cut at the longest wait says so');
    const raw = await fetch(`${base}/r/${b.json.id}.json`);
    const rawText = await raw.text();
    check(raw.status === 200 && rawText === fullText, 'the raw JSON comes back byte for byte');
}
{
    const page = await get(`/r/${c.json.id}`);
    check(!page.text.includes('<script>alert') && page.text.includes('&lt;script&gt;alert(1)&lt;/script&gt;'), 'names are escaped');
    check(page.text.includes('ник: everyone bold xhttpevilexample _<') || page.text.includes('ник: everyone bold xhttpevilexample _ '), 'the nick as cleaned');
}
{
    const list = await get('/');
    check(list.status === 200 && list.text.includes(a.json.id) && list.text.includes(b.json.id), 'the list shows the results');
    check(list.text.includes('<option value="NVIDIA GeForce RTX 4070 Ti SUPER"'), 'the card filter lists the card');
    const filtered = await get(`/?gpu=${encodeURIComponent('<script>alert(1)</script> Radeon')}`);
    check(filtered.text.includes(c.json.id) && !filtered.text.includes(a.json.id), 'filtered by the card');
    const byVersion = await get('/?version=0.75.1&lang=en');
    check(byVersion.text.includes('The latest results') && byVersion.text.includes(a.json.id), 'filtered by the version, in English');
    const api = JSON.parse((await get('/api/results')).text);
    check(Array.isArray(api.results) && api.results.length >= 3 && api.results.every((r) => !('delete_hash' in r) && !('page' in r)), 'the JSON list (no token hashes)');
    const missing = await get('/r/2026-12-20-zzzzz');
    check(missing.status === 404, 'an unknown result: 404');
}

// ---------------------------------------------------------------------------
section('validation rejects');

const mutate = (fn) => {
    const doc = normal();
    fn(doc);
    return JSON.stringify(doc);
};
const rejects = [
    ['not JSON', 'not json', 400, 'bad_json'],
    ['empty body', '', 400, 'bad_json'],
    ['not UTF-8', Buffer.from([0x7b, 0x22, 0xff, 0xfe, 0x22, 0x7d]), 400, 'bad_json'],
    ['a JSON array', '[]', 422, 'unsupported_format'],
    ['the old format', mutate((d) => (d.format = 'openrts-bench/1')), 422, 'unsupported_format'],
    ['no format', mutate((d) => delete d.format), 422, 'unsupported_format'],
    ['an unknown kind', mutate((d) => (d.kind = 'weird')), 422, 'invalid', 'kind'],
    ['a missing field', mutate((d) => delete d.segments[0].summary.fps), 422, 'invalid', 'segments[0].summary.fps'],
    ['an unknown field', mutate((d) => (d.computer.hostname = 'MY-PC')), 422, 'invalid', 'computer.hostname'],
    ['a CPUID group not whole', mutate((d) => (d.computer.cpu_vendor = 'AuthenticAMD')), 422, 'invalid', 'computer.cpu_family'],
    ['a CPUID vendor too long', mutate((d) => Object.assign(d.computer, { cpu_vendor: 'AuthenticAMD-AuthenticAMD', cpu_family: 25, cpu_model: 33, cpu_stepping: 2 })), 422, 'invalid', 'computer.cpu_vendor'],
    ['a stage not a number', mutate((d) => (d.segments[0].cpu_stages = { update: '1' })), 422, 'invalid', 'segments[0].cpu_stages.update'],
    ['a stage named oddly', mutate((d) => (d.segments[0].cpu_stages = { '<b>': 1 })), 422, 'invalid', 'segments[0].cpu_stages'],
    ['a refresh rate of 0', mutate((d) => (d.computer.refresh_hz = 0)), 422, 'invalid', 'computer.refresh_hz'],
    ['a PCI id as text', mutate((d) => Object.assign(d.computer, { gpu_vendor_id: '10DE', gpu_device_id: 10370 })), 422, 'invalid', 'computer.gpu_vendor_id'],
    ['an unknown top field', mutate((d) => (d.user = 'x')), 422, 'invalid', 'user'],
    ['a number as text', mutate((d) => (d.segments[0].summary.fps = '257')), 422, 'invalid', 'segments[0].summary.fps'],
    ['a negative number', mutate((d) => (d.segments[0].summary.low1 = -1)), 422, 'invalid', 'segments[0].summary.low1'],
    ['a width of 0', mutate((d) => (d.segments[0].settings.width = 0)), 422, 'invalid', 'segments[0].settings.width'],
    ['a fraction where a whole number', mutate((d) => (d.computer.processors = 8.5)), 422, 'invalid', 'computer.processors'],
    ['measure_s 0', mutate((d) => (d.measure_s = 0)), 422, 'invalid', 'measure_s'],
    ['a bad date', mutate((d) => (d.date = 'yesterday')), 422, 'invalid', 'date'],
    ['a bad version', mutate((d) => (d.version = '0.75.1; drop table')), 422, 'invalid', 'version'],
    ['a long name', mutate((d) => (d.computer.cpu = 'x'.repeat(129))), 422, 'invalid', 'computer.cpu'],
    ['an emoji in a name', mutate((d) => (d.computer.gpu = 'RTX 😀')), 422, 'invalid', 'computer.gpu'],
    ['a control character', mutate((d) => (d.computer.os = 'Windows\u0007')), 422, 'invalid', 'computer.os'],
    ['an unknown window', mutate((d) => (d.segments[0].settings.window = 'tiny')), 422, 'invalid', 'segments[0].settings.window'],
    ['a bool as a number', mutate((d) => (d.segments[0].settings.hdr = 1)), 422, 'invalid', 'segments[0].settings.hdr'],
    ['two parts in an ordinary result', mutate((d) => d.segments.push(d.segments[0])), 422, 'invalid', 'segments'],
    ['no parts', mutate((d) => (d.segments = [])), 422, 'invalid', 'segments'],
    ['a named part in an ordinary result', mutate((d) => (d.segments[0].segment = 'rts')), 422, 'invalid', 'segments[0].segment'],
    ['too many passes', mutate((d) => (d.segments[0].passes = Array.from({ length: 65 }, () => d.segments[0].passes[0]))), 422, 'invalid', 'segments[0].passes'],
    ['a bad pass name', mutate((d) => (d.segments[0].passes[0].name = '<b>x</b>')), 422, 'invalid', 'segments[0].passes[0].name'],
    ['too many notes', mutate((d) => (d.segments[0].notes = Array(9).fill('a'))), 422, 'invalid', 'segments[0].notes'],
    ['every frame sent (the result file)', normalFileText, 422, 'unsupported_format', 'format'],
    ['frames and series both', mutate((d) => (d.segments[0].frames = {})), 422, 'invalid', 'segments[0].frames'],
    ['a series array shorter', mutate((d) => d.segments[0].series.min_ms.pop()), 422, 'invalid', 'segments[0].series.min_ms'],
    ['an unknown bin length', mutate((d) => (d.segments[0].series.bin_s = 0.3)), 422, 'invalid', 'segments[0].series.bin_s'],
    ['a null mean in a bin with frames', mutate((d) => (d.segments[0].series.mean_ms[5] = null)), 422, 'invalid', 'segments[0].series.mean_ms[5]'],
    ['a time out of range', mutate((d) => (d.segments[0].series.cpu_ms[7] = 1e9)), 422, 'invalid', 'segments[0].series.cpu_ms[7]'],
    ['a fractional frame count', mutate((d) => (d.segments[0].series.frames[3] += 0.5)), 422, 'invalid', 'segments[0].series.frames[3]'],
    ['a text GPU time', mutate((d) => (d.segments[0].series.gpu_ms[2] = 'x')), 422, 'invalid', 'segments[0].series.gpu_ms[2]'],
    ['a mean past the slowest frame', mutate((d) => (d.segments[0].series.mean_ms[4] = d.segments[0].series.max_ms[4] + 1)), 422, 'invalid', 'segments[0].series.mean_ms[4]'],
    ['more GPU frames than frames', mutate((d) => (d.segments[0].series.gpu_frames[6] = d.segments[0].series.frames[6] + 1)), 422, 'invalid', 'segments[0].series.gpu_frames[6]'],
    ['bins not adding up to the frames', mutate((d) => (d.segments[0].series.frames[0] += 1)), 422, 'invalid', 'segments[0].series.frames'],
    ['loading not adding up', mutate((d) => (d.segments[0].loading.frames += 1)), 422, 'invalid', 'segments[0].series.loading'],
    ['bins not matching the seconds', mutate((d) => (d.segments[0].summary.seconds *= 2)), 422, 'invalid', 'segments[0].series.frames'],
    ['a time in an empty bin', mutate((d) => {
        const se = d.segments[0].series;
        se.frames.push(0);
        se.gpu_frames.push(0);
        se.loading.push(0);
        se.min_ms.push(5);
        for (const key of ['max_ms', 'mean_ms', 'cpu_ms', 'gpu_ms']) se[key].push(null);
    }), 422, 'invalid', `segments[0].series.min_ms[${normal().segments[0].series.frames.length}]`],
    ['too many bins', mutate((d) => {
        const se = d.segments[0].series;
        while (se.frames.length <= LIMITS.bins) {
            se.frames.push(0);
            se.gpu_frames.push(0);
            se.loading.push(0);
            for (const key of ['min_ms', 'max_ms', 'mean_ms', 'cpu_ms', 'gpu_ms']) se[key].push(null);
        }
    }), 422, 'invalid', 'segments[0].series.frames'],
    ['too many frames in a part', mutate((d) => (d.segments[0].summary.frames = LIMITS.framesPerSegment + 1)), 422, 'invalid', 'segments[0].summary.frames'],
];
{
    const f = full();
    f.segments[1].segment = f.segments[0].segment;
    rejects.push(['a part twice', JSON.stringify(f), 422, 'invalid', 'segments[1].segment']);
    const g = full();
    while (g.segments.length < 9) g.segments.push({ ...g.segments[0], segment: `p${g.segments.length}` });
    rejects.push(['too many parts', JSON.stringify(g), 422, 'invalid', 'segments']);
}
for (const [what, body, status, error, field] of rejects) {
    const r = await post(body);
    check(r.status === status && r.json?.error === error && (!field || r.json?.field === field) && typeof r.json?.message === 'string',
        `${what}: ${status} ${error}${field ? ` at ${field}` : ''} (got ${r.status} ${JSON.stringify(r.json)})`);
}
{
    const r = await post(normalText, { type: 'text/plain' });
    check(r.status === 415 && r.json?.error === 'unsupported_media_type', `text/plain: 415 (got ${r.status})`);
    const bad = await post(Buffer.concat([Buffer.from([0x1f, 0x8b, 0x08, 0x00]), Buffer.from('this is not deflate data at all')]), { gz: true });
    check(bad.status === 400 && bad.json?.error === 'bad_gzip', `broken gzip: 400 bad_gzip (got ${bad.status} ${JSON.stringify(bad.json)})`);
    const get405 = await fetch(`${base}/api/results/2026-12-20-abcde`, { method: 'GET' });
    check(get405.status === 405, 'GET on a result\'s API: 405');
}
{
    // The processor by CPUID and the card's PCI ids: taken, shown on the page.
    const doc = normal();
    Object.assign(doc.computer, { cpu_vendor: 'AuthenticAMD', cpu_family: 25, cpu_model: 33, cpu_stepping: 2, gpu_vendor_id: 0x10de, gpu_device_id: 0x2882, refresh_hz: 240 });
    doc.segments[0].cpu_stages = { update: 0.35, wait: 1.2, prepare: 0.65, submit: 0.31, join: 0.01 };
    const r = await post(JSON.stringify(doc));
    check(r.status === 201, `the ids taken (got ${r.status} ${JSON.stringify(r.json)})`);
    const page = await (await fetch(`${base}/r/${r.json.id}`)).text();
    check(page.includes('10DE:2882') && page.includes('AuthenticAMD, семейство 25, модель 33, степпинг 2'), 'the ids on the page');
    check(page.includes('240 Гц'), 'the monitor on the page');
    check(!page.includes('по очереди') && !page.includes('Диагностика'), 'an ordinary result: no diagnostics');
    check(page.includes('ожидание картинки окна 1,20 · подготовка 0,65 · обновление сцены 0,35 · отправка и показ 0,31') && !page.includes('ожидание потоков'),
        'the CPU\'s stages on the page, the longest first, the tiny ones left out');
}
{
    // The processor and the video card by turns: the part's line and the
    // run's diagnostics (a frame of 24.6 ms of 13.0 + 12.7).
    const doc = normal();
    Object.assign(doc.segments[0].summary, { fps: 40.7, cpu_ms: 12.98, gpu_ms: 12.67, wait_ms: 11.5 });
    const r = await post(JSON.stringify(doc));
    const page = await (await fetch(`${base}/r/${r.json.id}`)).text();
    check(page.includes('работают по очереди: кадр 24,6 мс ≈ процессор 13,0 + видеокарта 12,7 мс') && page.includes('Диагностика:'), 'by turns marked');
}
{
    // A path in a name is taken out, and the stored JSON has it no more.
    const doc = normal();
    doc.computer.os = 'Windows 11 C:\\Users\\vlad\\AppData\\Local\\openRTS (26200)';
    const r = await post(JSON.stringify(doc));
    check(r.status === 201 && Array.isArray(r.json?.stripped) && r.json.stripped.includes('computer.os'), `a path is stripped (got ${r.status} ${JSON.stringify(r.json)})`);
    const raw = await (await fetch(`${base}/r/${r.json.id}.json`)).text();
    check(!raw.includes('Users') && !raw.includes('vlad') && JSON.parse(raw).computer.os === 'Windows 11 (26200)', 'the stored JSON has no path');
}

// ---------------------------------------------------------------------------
section('size cap');

{
    // Exactly the cap: taken (whitespace padding keeps it valid JSON).
    const atCap = normalText + ' '.repeat(LIMITS.jsonBytes - Buffer.byteLength(normalText));
    const ok = await post(atCap);
    check(ok.status === 201, `${LIMITS.jsonBytes} bytes: taken (got ${ok.status} ${JSON.stringify(ok.json)})`);
    const over = await post(atCap + ' ');
    check(over.status === 413 && over.json?.error === 'too_large', `one byte over: 413 (got ${over.status})`);
    const bomb = zlib.gzipSync(Buffer.concat([Buffer.from(normalText), Buffer.alloc(LIMITS.jsonBytes, 0x20)]));
    const r = await post(bomb, { gz: true });
    check(bomb.length < 100000 && r.status === 413 && r.json?.error === 'too_large', `a gzip that unpacks past the cap: 413 (got ${r.status})`);
    const file = await post(fullFileGz, { gz: true });
    check(file.status === 422 && file.json?.error === 'unsupported_format', `the full result file with every frame (${fullFileText.length} B): refused (got ${file.status})`);
    const big = await post(Buffer.alloc(LIMITS.bodyBytes + 10, 0x20));
    check(big.status === 413, `a body past the cap: 413 (got ${big.status})`);
}

// ---------------------------------------------------------------------------
section('rate limit');

{
    const address = '198.51.100.23';
    const codes = [];
    for (let i = 0; i < 6; ++i) codes.push((await post('{"format":"x"}', { address })).status);
    check(codes.slice(0, 5).every((s) => s === 422) && codes[5] === 429, `5 a minute from one address, the 6th 429 (got ${codes.join(',')})`);
    const other = await post('{"format":"x"}', { address: '198.51.100.24' });
    check(other.status === 422, 'another address is not held back');
    const r = await post(normalText, { address });
    check(r.status === 429 && r.headers.get('retry-after') === '60' && r.json?.error === 'rate_limited', 'a valid upload is held back too, with Retry-After');
}

// ---------------------------------------------------------------------------
section('Discord stub');

for (let i = 0; i < 40 && stub.posts.length < 3; ++i) await sleep(100);
await sleep(500);
check(stub.posts.length === 3, `the posts' cap: 3 a minute (got ${stub.posts.length})`);
{
    const first = stub.posts.find((p) => p.body.content.includes(a.json.id));
    check(first && first.url.includes('wait=true'), 'posted with ?wait=true (the message id comes back)');
    check(first && first.body.allowed_mentions && first.body.allowed_mentions.parse.length === 0, 'allowed_mentions: {parse: []}');
    check(first && first.body.content.includes(`${base}/r/${a.json.id}`), 'the link in the post');
    check(first && first.body.content.includes('**257**') && first.body.content.includes('`NVIDIA GeForce RTX 4070 Ti SUPER`'), 'the headline and the card');
    check(first && first.body.content.includes('Vlad\\_test'), 'the nick, its underscore escaped');
    const third = stub.posts.find((p) => p.body.content.includes(c.json.id));
    check(third && !third.body.content.includes('@') && !third.body.content.includes('http://evil') && !third.body.content.includes('**bold**'), 'the nick has no @, link or markdown');
    check(third && third.body.content.includes('`<script>alert(1)</script> Radeon`'), 'a name with markup goes in a code span');
}

// ---------------------------------------------------------------------------
section('delete');

{
    const url = `${base}/api/results/${a.json.id}`;
    const none = await fetch(url, { method: 'DELETE', headers: { 'cf-connecting-ip': nextAddress() } });
    check(none.status === 401, `no token: 401 (got ${none.status})`);
    const wrong = await fetch(url, { method: 'DELETE', headers: { authorization: `Bearer ${b.json.delete_token}`, 'cf-connecting-ip': nextAddress() } });
    check(wrong.status === 403, `another result's token: 403 (got ${wrong.status})`);
    const ok = await fetch(url, { method: 'DELETE', headers: { authorization: `Bearer ${a.json.delete_token}`, 'cf-connecting-ip': nextAddress() } });
    const okJson = await ok.json();
    check(ok.status === 200 && okJson.deleted === true && okJson.id === a.json.id, 'the token deletes it');
    check((await get(`/r/${a.json.id}`)).status === 404 && (await get(`/r/${a.json.id}.json`)).status === 404, 'the page and the JSON are gone');
    const again = await fetch(url, { method: 'DELETE', headers: { authorization: `Bearer ${a.json.delete_token}`, 'cf-connecting-ip': nextAddress() } });
    check(again.status === 404, 'deleted twice: 404');
    for (let i = 0; i < 30 && !stub.deletes.length; ++i) await sleep(100);
    check(stub.deletes.length === 1 && stub.deletes[0] === `/api/webhooks/1/stub-token/messages/${stub.posts.find((p) => p.body.content.includes(a.json.id))?.id}`, `its Discord post deleted (${stub.deletes.join(', ')})`);
    const left = runWrangler(['d1', 'execute', 'openrts-bench', '--local', '--persist-to', state, '--json', '--command',
        `SELECT (SELECT COUNT(*) FROM results WHERE id = '${a.json.id}') + (SELECT COUNT(*) FROM segments WHERE result_id = '${a.json.id}') + (SELECT COUNT(*) FROM raw_chunks WHERE result_id = '${a.json.id}') AS n`]);
    check(/"n":\s*0/.test(left.stdout), 'no rows of it are left');
}

// ---------------------------------------------------------------------------
section('no client address kept');

{
    // Every file of the local state (D1's SQLite files and the rest), as
    // bytes: no address and no plain hash of one anywhere in them.
    const files = [];
    const walk = (dir) => {
        for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
            const p = path.join(dir, entry.name);
            if (entry.isDirectory()) walk(p);
            else files.push(p);
        }
    };
    walk(state);
    const d1Files = files.filter((f) => f.split(path.sep).includes('d1'));
    const bytes = Buffer.concat(d1Files.map((f) => fs.readFileSync(f)));
    check(d1Files.some((f) => f.endsWith('.sqlite')) && bytes.includes(Buffer.from(b.json.id)), 'the local D1 files read (they hold the results)');
    const addresses = [...used, '127.0.0.1'];
    const inDb = addresses.filter((ip) => bytes.includes(Buffer.from(ip)));
    check(inDb.length === 0, `no address in D1 (found: ${inDb.join(', ')})`);
    // The rest of the local state too (the local runtime's request traces
    // name the server, 127.0.0.1, in their URLs; never the client's).
    const allBytes = Buffer.concat(files.map((f) => fs.readFileSync(f)));
    const anywhere = [...used].filter((ip) => allBytes.includes(Buffer.from(ip)));
    check(anywhere.length === 0, `no client address anywhere in the local state, traces included (found: ${anywhere.join(', ')})`);
    const hashes = (await Promise.all([...used].map(async (ip) => {
        const digest = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(ip));
        return Buffer.from(digest).toString('hex');
    }))).filter((h) => bytes.includes(Buffer.from(h)));
    check(hashes.length === 0, 'no address hash in D1 either');
    // The tables as D1 gives them (the stored JSON is gzip in the files:
    // read back unpacked through the site).
    const tables = runWrangler(['d1', 'execute', 'openrts-bench', '--local', '--persist-to', state, '--json', '--command',
        'SELECT * FROM results; SELECT * FROM segments;']).stdout;
    check(tables.includes(b.json.id) && addresses.every((ip) => !tables.includes(ip)), 'no address in the tables\' rows');
    for (const id of [b.json.id, c.json.id]) {
        const raw = await (await fetch(`${base}/r/${id}.json`)).text();
        check(addresses.every((ip) => !raw.includes(ip)), `no address in the stored JSON of ${id}`);
    }
    await sleep(300);
    const log = fs.readFileSync(devLog, 'utf8');
    const inLog = [...used].filter((ip) => log.includes(ip));
    check(inLog.length === 0, `no address in the dev server's log (found: ${inLog.join(', ')})`);
    // The local runtime's captured console logs (Workers Logs' stand-in).
    const q = await fetch(`${base}/cdn-cgi/local/explorer/api/local/observability/query`, {
        method: 'POST',
        headers: { 'content-type': 'application/json' },
        body: JSON.stringify({ sql: 'SELECT * FROM logs' }),
    }).catch(() => null);
    if (q && q.ok) {
        const text = await q.text();
        const inConsole = [...used].filter((ip) => text.includes(ip));
        check(inConsole.length === 0, `no address in the Worker's console logs (found: ${inConsole.join(', ')})`);
    } else {
        console.log('   (the local console-log store was not there to read)');
    }
}

stopDev();
stubServer.close();
console.log(`\n${passed} passed, ${failures} failed`);
process.exit(failures ? 1 : 0);
