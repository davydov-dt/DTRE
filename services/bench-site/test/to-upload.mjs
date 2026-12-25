// The game's upload (openrts-bench-upload/1) made of its result file
// (openrts-bench/2), as viewer/src/benchmark_site.cpp makes it: the same
// keys, each part's "frames" replaced in place by "series", the frames in
// bins of bin_s seconds (a frame in the bin of its end), times rounded to
// 0.01 ms. The same sums in the same order, so the game's upload and this
// one are the same numbers (the end-to-end check compares them). For the
// tests only: the site itself never sees a frame.

export const BIN_SECONDS = [0.1, 0.25, 0.5, 1, 2, 5, 10];
export const MOST_BINS = 300;

const hundredths = (ms) => Math.round(ms * 100) / 100;

export function seriesOf(frames) {
    const n = frames.frame_ms.length;
    let total = 0;
    for (let i = 0; i < n; ++i) total += frames.frame_ms[i];
    const seconds = total / 1000;
    const binsFor = (bin) => Math.max(1, Math.ceil(seconds / bin - 1e-9));
    const bin = BIN_SECONDS.find((b) => binsFor(b) <= MOST_BINS) ?? BIN_SECONDS[BIN_SECONDS.length - 1];
    const bins = binsFor(bin);
    const count = new Array(bins).fill(0);
    const gpuCount = new Array(bins).fill(0);
    const load = new Array(bins).fill(0);
    const lo = new Array(bins).fill(Infinity);
    const hi = new Array(bins).fill(0);
    const sum = new Array(bins).fill(0);
    const cpu = new Array(bins).fill(0);
    const gpu = new Array(bins).fill(0);
    const loading = frames.loading_frames;
    let next = 0;
    let t = 0;
    for (let i = 0; i < n; ++i) {
        const ms = frames.frame_ms[i];
        t += ms / 1000;
        const c = Math.min(bins - 1, Math.max(0, Math.floor((t - 1e-9) / bin)));
        ++count[c];
        lo[c] = Math.min(lo[c], ms);
        hi[c] = Math.max(hi[c], ms);
        sum[c] += ms;
        cpu[c] += frames.cpu_ms[i];
        const g = frames.gpu_ms[i];
        if (g !== null) {
            gpu[c] += g;
            ++gpuCount[c];
        }
        if (next < loading.length && loading[next] === i) {
            ++load[c];
            ++next;
        }
    }
    const mean = (sums, counts) => sums.map((v, c) => (counts[c] ? hundredths(v / counts[c]) : null));
    return {
        bin_s: bin,
        frames: count,
        min_ms: lo.map((v, c) => (count[c] ? hundredths(v) : null)),
        max_ms: hi.map((v, c) => (count[c] ? hundredths(v) : null)),
        mean_ms: mean(sum, count),
        cpu_ms: mean(cpu, count),
        gpu_ms: mean(gpu, gpuCount),
        gpu_frames: gpuCount,
        loading: load,
    };
}

export function toUpload(result) {
    const out = {};
    for (const [key, value] of Object.entries(result)) {
        if (key === 'format') out.format = 'openrts-bench-upload/1';
        else if (key === 'segments') {
            out.segments = value.map((part) => {
                const p = {};
                for (const [name, member] of Object.entries(part)) {
                    if (name === 'frames') p.series = seriesOf(member);
                    else p[name] = member;
                }
                return p;
            });
        } else out[key] = value;
    }
    return out;
}
