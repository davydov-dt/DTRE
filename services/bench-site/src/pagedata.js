// The page's data, made once at the upload: the result as sent, each part's
// series (the game's bins: the frames' count, the shortest and the longest
// frame, the means of the frame, the processor and the video card, the
// frames with an upload or a compile) as its graph's columns.

const round3 = (x) => Math.round(x * 1000) / 1000;

// The scale as the game's graph has it (viewer/src/benchmark_graph.cpp): a
// round top over the frames' 99th percentile with a third to spare, in 2
// to 5 steps of a round size.
export function graphScale(p99) {
    const wanted = Math.max(p99 * 1.3, 2);
    for (const step of [0.5, 1, 2, 2.5, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000]) {
        if (wanted / step > 5) continue;
        return { top: Math.ceil(wanted / step) * step, step };
    }
    return { top: Math.ceil(wanted / 1000) * 1000, step: 1000 };
}

// A part's graph: the game's bins as its columns (the upload's series,
// checked by validate.js), the scale over the part's P99.
export function graphOf(segment) {
    const se = segment.series;
    const scale = graphScale(segment.summary.p99_ms);
    return {
        slice: se.bin_s,
        seconds: round3(segment.summary.seconds),
        top: scale.top,
        step: scale.step,
        n: se.frames,
        lo: se.min_ms,
        hi: se.max_ms,
        mean: se.mean_ms,
        cpu: se.cpu_ms,
        gpu: se.gpu_ms,
        gn: se.gpu_frames,
        load: se.loading,
    };
}

export function buildPage(doc) {
    return {
        v: 1,
        format: doc.format,
        kind: doc.kind,
        scene: doc.scene,
        version: doc.version,
        date: doc.date,
        measure_s: doc.measure_s,
        computer: doc.computer,
        segments: doc.segments.map((s) => ({
            segment: s.segment,
            settings: s.settings,
            settle: s.settle,
            notes: s.notes,
            cpu_stages: s.cpu_stages,
            summary: s.summary,
            gpu_timers: s.gpu_timers,
            passes: s.passes,
            draws: s.draws,
            loading: s.loading,
            graph: graphOf(s),
        })),
    };
}
