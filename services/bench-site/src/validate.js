// The upload's checks: a benchmark result as the game sends it
// (docs/benchmark.md, "The site": "openrts-bench-upload/1"), nothing more
// and nothing else. It is the game's result file (openrts-bench/2) with each
// part's frames replaced by the frame times' series in bins (the graph's
// columns, made by the game): every key known, every value of its type and
// in its range, the bins adding up to the summary's frames; anything else is
// refused with the field's path in the message.

export const FORMAT = 'openrts-bench-upload/1';
// The game's own result file: not taken (its every frame is too much work
// for a free Worker's 10 ms; the game sends the upload format instead).
export const FILE_FORMAT = 'openrts-bench/2';

// A bin's length, as the game picks it: the shortest of these that gives a
// part at most 300 bins (a 40 s part 0.25 s, a 90 s run 0.5 s).
export const BIN_SECONDS = [0.1, 0.25, 0.5, 1, 2, 5, 10];

// The limits (README.md). What the game sends is small, whatever the FPS
// (the bins, not the frames, make its size): an ordinary 90 s run about
// 8 KB, a full run of 6 x 40 s about 45 KB; the most it can make (6 parts of
// 300 bins, every time 7 digits) about 150 KB. Checking the largest upload
// the cap lets in takes about 1 ms in Node (README.md, "CPU time").
export const LIMITS = {
    bodyBytes: 256 * 1024,          // on the wire (gzip or not)
    jsonBytes: 256 * 1024,          // unpacked
    segments: 8,
    bins: 400,                      // a part's most bins
    framesPerSegment: 10000000,     // a part's frames (counted, not sent)
    passes: 64,
    notes: 8,
    nickChars: 32,
};

class Invalid extends Error {
    constructor(field, problem) {
        super(`${field}: ${problem}`);
        this.field = field;
    }
}

const fail = (field, problem) => {
    throw new Invalid(field, problem);
};

const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);

// `optional`: the keys it may have besides.
function keys(value, field, wanted, optional = []) {
    if (!isObject(value)) fail(field, 'must be an object');
    for (const key of Object.keys(value))
        if (!wanted.includes(key) && !optional.includes(key)) fail(field ? `${field}.${key}` : key, 'unknown field');
    for (const key of wanted)
        if (!(key in value)) fail(field ? `${field}.${key}` : key, 'missing');
}

function number(value, field, min, max) {
    if (typeof value !== 'number' || !Number.isFinite(value)) fail(field, 'must be a number');
    if (value < min || value > max) fail(field, `must be from ${min} to ${max}`);
    return value;
}

function whole(value, field, min, max) {
    number(value, field, min, max);
    if (!Number.isInteger(value)) fail(field, 'must be a whole number');
    return value;
}

function bool(value, field) {
    if (typeof value !== 'boolean') fail(field, 'must be true or false');
    return value;
}

// Text a person may read: letters, marks, digits, punctuation, spaces and
// a few symbols hardware names carry (+ = < > | ~ ° ® ™ ©); no control
// characters, no emoji.
const TEXT = /^[\p{L}\p{M}\p{N}\p{P}\p{Zs}+=<>|~°®™©]*$/u;

// Anything that looks like a file's path ("C:\Users\...", "/home/...",
// "\\server\share", "%APPDATA%"): taken out where it appears (the game
// writes none; a result made by hand might).
const PATH_LIKE = /(?:[A-Za-z]:[\\/]|\\\\|~[\\/]|%[A-Za-z_]+%|\/(?:Users|home|mnt|Volumes|root|tmp|var|private)\/)[^\s"',;]*/g;

function text(value, field, max, state, pattern = TEXT) {
    if (typeof value !== 'string') fail(field, 'must be a string');
    if (value.length > max) fail(field, `must be at most ${max} characters`);
    if (!pattern.test(value)) fail(field, 'has characters that are not allowed');
    const stripped = value.replace(PATH_LIKE, '');
    if (stripped !== value) {
        state.changed = true;
        state.stripped.push(field);
        return stripped.replace(/\s{2,}/g, ' ').trim();
    }
    return value;
}

function oneOf(value, field, allowed) {
    if (!allowed.includes(value)) fail(field, `must be one of ${allowed.join(', ')}`);
    return value;
}

function matches(value, field, pattern, what) {
    if (typeof value !== 'string' || !pattern.test(value)) fail(field, `must be ${what}`);
    return value;
}

const CPU_ID = ['cpu_vendor', 'cpu_family', 'cpu_model', 'cpu_stepping'];
// The computer's facts besides (the game from 2026-12-23): the monitor's refresh rate.
const COMPUTER_MORE = ['refresh_hz'];
const GPU_ID = ['gpu_vendor_id', 'gpu_device_id'];

const MS = 100000; // the longest time in ms anything may say (100 s)
const MB = 1 << 24; // 16 TB in MB
const U32 = 0xffffffff;

function checkSegment(s, field, kind, state) {
    keys(s, field, ['segment', 'settings', 'settle', 'notes', 'summary', 'gpu_timers', 'passes', 'draws', 'loading', 'series'], ['cpu_stages']);
    // The CPU's frame by its stages (the game from 2026-12-23): each one's
    // mean in ms by its English key ("update", "prepare" ... "submit").
    if ('cpu_stages' in s) {
        const cs = s.cpu_stages;
        if (!isObject(cs)) fail(`${field}.cpu_stages`, 'must be an object');
        const names = Object.keys(cs);
        if (names.length > 32) fail(`${field}.cpu_stages`, 'at most 32 stages');
        for (const name of names) {
            matches(name, `${field}.cpu_stages`, /^[a-z][a-z0-9_ ]{0,23}$/, 'stages named in lower-case English');
            number(cs[name], `${field}.cpu_stages.${name}`, 0, MS);
        }
    }
    if (kind === 'normal') {
        if (s.segment !== '') fail(`${field}.segment`, 'must be "" in an ordinary result');
    } else {
        matches(s.segment, `${field}.segment`, /^[a-z0-9][a-z0-9_-]{0,31}$/, 'a part\'s key ("rts", "new-low" ...)');
    }

    const st = s.settings;
    const sf = `${field}.settings`;
    keys(st, sf, ['width', 'height', 'window', 'renderer', 'preset', 'aa', 'hdr', 'grass', 'draw_distance']);
    whole(st.width, `${sf}.width`, 1, 16384);
    whole(st.height, `${sf}.height`, 1, 16384);
    oneOf(st.window, `${sf}.window`, ['windowed', 'borderless', 'fullscreen']);
    oneOf(st.renderer, `${sf}.renderer`, ['rts', 'new']);
    matches(st.preset, `${sf}.preset`, /^[a-z0-9_]{1,24}$/, 'a preset\'s key');
    matches(st.aa, `${sf}.aa`, /^[a-z0-9-]{1,32}$/, 'an anti-aliasing key');
    bool(st.hdr, `${sf}.hdr`);
    bool(st.grass, `${sf}.grass`);
    whole(st.draw_distance, `${sf}.draw_distance`, 0, 1000000);

    keys(s.settle, `${field}.settle`, ['seconds', 'timed_out']);
    number(s.settle.seconds, `${field}.settle.seconds`, 0, 3600);
    bool(s.settle.timed_out, `${field}.settle.timed_out`);

    if (!Array.isArray(s.notes)) fail(`${field}.notes`, 'must be an array');
    if (s.notes.length > LIMITS.notes) fail(`${field}.notes`, `at most ${LIMITS.notes}`);
    s.notes = s.notes.map((note, i) => text(note, `${field}.notes[${i}]`, 300, state));

    const sm = s.summary;
    const mf = `${field}.summary`;
    keys(sm, mf, ['frames', 'seconds', 'fps', 'low1', 'low01', 'p50_ms', 'p95_ms', 'p99_ms', 'worst_ms', 'cpu_ms', 'update_ms', 'wait_ms',
        'gpu_ms', 'load_s', 'background_s', 'peak_commit_mb', 'peak_working_set_mb', 'vram_peak_mb']);
    whole(sm.frames, `${mf}.frames`, 1, LIMITS.framesPerSegment);
    number(sm.seconds, `${mf}.seconds`, 0, 3600);
    for (const key of ['fps', 'low1', 'low01']) number(sm[key], `${mf}.${key}`, 0, 100000);
    for (const key of ['p50_ms', 'p95_ms', 'p99_ms', 'worst_ms', 'cpu_ms', 'update_ms', 'wait_ms', 'gpu_ms']) number(sm[key], `${mf}.${key}`, 0, MS);
    number(sm.load_s, `${mf}.load_s`, 0, 86400);
    number(sm.background_s, `${mf}.background_s`, 0, 3600);
    for (const key of ['peak_commit_mb', 'peak_working_set_mb', 'vram_peak_mb']) whole(sm[key], `${mf}.${key}`, 0, MB);

    bool(s.gpu_timers, `${field}.gpu_timers`);

    if (!Array.isArray(s.passes)) fail(`${field}.passes`, 'must be an array');
    if (s.passes.length > LIMITS.passes) fail(`${field}.passes`, `at most ${LIMITS.passes}`);
    s.passes.forEach((p, i) => {
        const pf = `${field}.passes[${i}]`;
        keys(p, pf, ['name', 'key', 'mean_ms', 'p95_ms']);
        matches(p.name, `${pf}.name`, /^[A-Za-z0-9][A-Za-z0-9 '’().,+-]{0,63}$/, 'a pass\'s English name');
        matches(p.key, `${pf}.key`, /^[a-z0-9_]{1,64}$/, 'a pass\'s key');
        number(p.mean_ms, `${pf}.mean_ms`, 0, MS);
        number(p.p95_ms, `${pf}.p95_ms`, 0, MS);
    });

    const d = s.draws;
    keys(d, `${field}.draws`, ['draws', 'draws_max', 'dispatches', 'dispatches_max']);
    number(d.draws, `${field}.draws.draws`, 0, U32);
    whole(d.draws_max, `${field}.draws.draws_max`, 0, Number.MAX_SAFE_INTEGER);
    number(d.dispatches, `${field}.draws.dispatches`, 0, U32);
    whole(d.dispatches_max, `${field}.draws.dispatches_max`, 0, Number.MAX_SAFE_INTEGER);

    const l = s.loading;
    const lf = `${field}.loading`;
    keys(l, lf, ['textures', 'texture_bytes', 'models', 'model_bytes', 'pipelines', 'shaders', 'compile_ms', 'compile_longest_ms', 'frames']);
    for (const key of ['textures', 'texture_bytes', 'models', 'model_bytes', 'pipelines', 'shaders'])
        whole(l[key], `${lf}.${key}`, 0, Number.MAX_SAFE_INTEGER);
    number(l.compile_ms, `${lf}.compile_ms`, 0, 1e7);
    number(l.compile_longest_ms, `${lf}.compile_longest_ms`, 0, 1e7);
    whole(l.frames, `${lf}.frames`, 0, sm.frames);

    checkSeries(s.series, `${field}.series`, sm, l);
}

// A part's frame times in bins of bin_s seconds of the measure (a frame in
// the bin of its end): each bin's frames, the shortest, the longest and the
// mean frame, the processor's mean, the video card's mean over the frames
// it was read in (null: none), those frames' count, and the frames with an
// upload or a compile. An empty bin: nulls and zeros.
function checkSeries(se, ff, sm, l) {
    const arrays = ['frames', 'min_ms', 'max_ms', 'mean_ms', 'cpu_ms', 'gpu_ms', 'gpu_frames', 'loading'];
    keys(se, ff, ['bin_s', ...arrays]);
    if (!BIN_SECONDS.includes(se.bin_s)) fail(`${ff}.bin_s`, `must be one of ${BIN_SECONDS.join(', ')}`);
    if (!Array.isArray(se.frames)) fail(`${ff}.frames`, 'must be an array');
    const bins = se.frames.length;
    if (bins < 1 || bins > LIMITS.bins) fail(`${ff}.frames`, `must have 1 to ${LIMITS.bins} bins`);
    for (const key of arrays) {
        if (!Array.isArray(se[key])) fail(`${ff}.${key}`, 'must be an array');
        if (se[key].length !== bins) fail(`${ff}.${key}`, `must have as many bins as frames (${bins})`);
    }
    // As many bins as the part's seconds make (a bin either way for the
    // last frame's rounding).
    const expected = Math.max(1, Math.ceil(sm.seconds / se.bin_s - 1e-9));
    if (Math.abs(bins - expected) > 1) fail(`${ff}.frames`, `must have about summary.seconds / bin_s (${expected}) bins, has ${bins}`);
    const ms = (v, at) => {
        if (typeof v !== 'number' || !(v >= 0 && v <= MS)) fail(at, `must be a number from 0 to ${MS}`);
        return v;
    };
    let frames = 0;
    let loading = 0;
    for (let i = 0; i < bins; ++i) {
        const n = se.frames[i];
        if (!Number.isInteger(n) || n < 0 || n > LIMITS.framesPerSegment) fail(`${ff}.frames[${i}]`, 'must be a whole number of frames');
        frames += n;
        const g = se.gpu_frames[i];
        if (!Number.isInteger(g) || g < 0 || g > n) fail(`${ff}.gpu_frames[${i}]`, `must be a whole number from 0 to the bin's frames (${n})`);
        const ld = se.loading[i];
        if (!Number.isInteger(ld) || ld < 0 || ld > n) fail(`${ff}.loading[${i}]`, `must be a whole number from 0 to the bin's frames (${n})`);
        loading += ld;
        if (n === 0) {
            for (const key of ['min_ms', 'max_ms', 'mean_ms', 'cpu_ms', 'gpu_ms'])
                if (se[key][i] !== null) fail(`${ff}.${key}[${i}]`, 'must be null in a bin without frames');
            continue;
        }
        const lo = ms(se.min_ms[i], `${ff}.min_ms[${i}]`);
        const hi = ms(se.max_ms[i], `${ff}.max_ms[${i}]`);
        const mean = ms(se.mean_ms[i], `${ff}.mean_ms[${i}]`);
        // Rounded to 0.01 ms by the game: a hundredth's slack.
        if (lo > hi || mean < lo - 0.011 || mean > hi + 0.011) fail(`${ff}.mean_ms[${i}]`, 'must be from the bin\'s min_ms to its max_ms');
        ms(se.cpu_ms[i], `${ff}.cpu_ms[${i}]`);
        if (g === 0) {
            if (se.gpu_ms[i] !== null) fail(`${ff}.gpu_ms[${i}]`, 'must be null when gpu_frames is 0');
        } else {
            ms(se.gpu_ms[i], `${ff}.gpu_ms[${i}]`);
        }
    }
    if (frames !== sm.frames) fail(`${ff}.frames`, `must add up to summary.frames (${sm.frames}), adds up to ${frames}`);
    if (loading !== l.frames) fail(`${ff}.loading`, `must add up to loading.frames (${l.frames}), adds up to ${loading}`);
}

// The result checked; `changed` when something was taken out (paths), the
// fields it was in `stripped`. Throws Invalid with the field's path.
export function checkResult(doc) {
    const state = { changed: false, stripped: [] };
    keys(doc, '', ['format', 'kind', 'scene', 'version', 'date', 'measure_s', 'computer', 'segments']);
    oneOf(doc.kind, 'kind', ['normal', 'full']);
    matches(doc.scene, 'scene', /^[a-z0-9][a-z0-9-]{0,47}$/, 'a scene\'s key');
    matches(doc.version, 'version', /^\d{1,3}\.\d{1,3}\.\d{1,3}(?:[-+][0-9A-Za-z.-]{1,32})?$/, 'a version ("0.75.1")');
    matches(doc.date, 'date', /^\d{4}-\d{2}-\d{2} \d{2}:\d{2}$/, 'a date ("2026-12-20 17:08")');
    whole(doc.measure_s, 'measure_s', 1, 600);

    const c = doc.computer;
    keys(c, 'computer', ['cpu', 'processors', 'ram_mb', 'os', 'gpu', 'api', 'driver', 'vram_mb', 'vram_budget_mb'], [...CPU_ID, ...GPU_ID, ...COMPUTER_MORE]);
    if ('refresh_hz' in c) whole(c.refresh_hz, 'computer.refresh_hz', 1, 1000);
    c.cpu = text(c.cpu, 'computer.cpu', 128, state);
    whole(c.processors, 'computer.processors', 0, 4096);
    whole(c.ram_mb, 'computer.ram_mb', 0, MB);
    c.os = text(c.os, 'computer.os', 96, state);
    c.gpu = text(c.gpu, 'computer.gpu', 128, state);
    c.api = text(c.api, 'computer.api', 32, state);
    c.driver = text(c.driver, 'computer.driver', 64, state);
    whole(c.vram_mb, 'computer.vram_mb', 0, 1 << 20);
    whole(c.vram_budget_mb, 'computer.vram_budget_mb', 0, 1 << 20);
    // The processor as it reports itself (CPUID) and the video card's PCI
    // ids (the game from 2026-12-23): each group whole or not there.
    const group = (names) => {
        const there = names.filter((name) => name in c);
        if (there.length > 0 && there.length < names.length) fail(`computer.${names.find((name) => !(name in c))}`, 'missing');
        return there.length > 0;
    };
    if (group(CPU_ID)) {
        matches(c.cpu_vendor, 'computer.cpu_vendor', /^[\x20-\x7e]{1,12}$/, 'a vendor of 12 characters at most ("AuthenticAMD")');
        whole(c.cpu_family, 'computer.cpu_family', 0, 4095);
        whole(c.cpu_model, 'computer.cpu_model', 0, 4095);
        whole(c.cpu_stepping, 'computer.cpu_stepping', 0, 15);
    }
    if (group(GPU_ID)) {
        whole(c.gpu_vendor_id, 'computer.gpu_vendor_id', 0, 0xffffffff);
        whole(c.gpu_device_id, 'computer.gpu_device_id', 0, 0xffffffff);
    }

    if (!Array.isArray(doc.segments)) fail('segments', 'must be an array');
    if (doc.segments.length < 1) fail('segments', 'must have at least one part');
    if (doc.kind === 'normal' && doc.segments.length !== 1) fail('segments', 'an ordinary result has one part');
    if (doc.segments.length > LIMITS.segments) fail('segments', `at most ${LIMITS.segments} parts`);
    let total = 0;
    const seen = new Set();
    doc.segments.forEach((s, i) => {
        checkSegment(s, `segments[${i}]`, doc.kind, state);
        if (seen.has(s.segment)) fail(`segments[${i}].segment`, 'is there twice');
        seen.add(s.segment);
        total += s.summary.frames;
    });
    return { changed: state.changed, stripped: state.stripped, frames: total };
}

// The format checked first, apart: an older or a newer game's file says so,
// and so does the game's own result file sent as it is.
export function checkFormat(doc) {
    if (!isObject(doc)) fail('', 'must be a JSON object');
    if (doc.format === FILE_FORMAT)
        fail('format', `"${FILE_FORMAT}" is the game's result file with every frame: send "${FORMAT}" (the game's Send button makes it)`);
    if (doc.format !== FORMAT) fail('format', `must be "${FORMAT}"`);
}

export { Invalid };

// The nick as kept: letters, digits, spaces, "-" and "_" (no markdown, no
// "@", no links: there is no dot or colon to make one), runs of spaces as
// one, at most 32 characters. Empty: none.
export function cleanNick(raw) {
    if (typeof raw !== 'string') return '';
    const kept = raw.normalize('NFC').replace(/[^\p{L}\p{M}\p{N} _-]/gu, '').replace(/\s+/g, ' ').trim();
    return [...kept].slice(0, LIMITS.nickChars).join('').trim();
}
