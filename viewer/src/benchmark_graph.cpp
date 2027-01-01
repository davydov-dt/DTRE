// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "benchmark_graph.hpp"

#include "ui_text.hpp"

#include <openrts/core/system_fonts.hpp>
#include <openrts/formats/png_file.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>

#ifdef OPENRTS_HAS_IMGUI
#include <imgui.h>
// The PNG's text: ImGui's copy of stb_truetype, a private one here.
#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#define OPENRTS_GRAPH_TEXT 1
#endif

namespace openrts::viewer {
namespace {

constexpr float nan = std::numeric_limits<float>::quiet_NaN();

// The scale: a round top over the frames' 99th percentile with a third to
// spare, in 2 to 5 steps of a round size.
void scale_for(BenchmarkGraph& graph, std::vector<float> frames) {
    std::erase_if(frames, [](const float ms) { return !(ms > 0.0f); });
    float p99 = 10.0f;
    if (!frames.empty()) {
        std::sort(frames.begin(), frames.end());
        p99 = frames[(std::min)(static_cast<std::size_t>(0.99 * static_cast<double>(frames.size())), frames.size() - 1)];
    }
    const float wanted = (std::max)(p99 * 1.3f, 2.0f);
    for (const float step : {0.5f, 1.0f, 2.0f, 2.5f, 5.0f, 10.0f, 20.0f, 25.0f, 50.0f, 100.0f, 200.0f, 250.0f, 500.0f, 1000.0f}) {
        if (wanted / step > 5.0f) continue;
        graph.step_ms = step;
        graph.top_ms = std::ceil(wanted / step) * step;
        return;
    }
    graph.step_ms = 1000.0f;
    graph.top_ms = std::ceil(wanted / 1000.0f) * 1000.0f;
}

// Each part's line of numbers over its graph.
[[nodiscard]] std::string numbers_line(const BenchmarkResult& r) {
    return r.gpu_ms > 0.0 ? trf("FPS %.0f · 1%% low %.0f · processor %.1f ms · video card %.1f ms", r.frames.fps, r.frames.low1, r.cpu_ms, r.gpu_ms)
                          : trf("FPS %.0f · 1%% low %.0f · processor %.1f ms · the video card not timed", r.frames.fps, r.frames.low1, r.cpu_ms);
}

[[nodiscard]] std::string part_title(const BenchmarkRun& run, const BenchmarkResult& r) {
    // The A/B run's parts at a fixed size: the size drawn.
    if (run.ab && r.segment.ends_with("p")) return benchmark_segment_label(r) + " · " + std::to_string(r.width) + "x" + std::to_string(r.height);
    if (run.full) return benchmark_segment_label(r);
    return benchmark_segment_label(r) + " · " + std::to_string(r.width) + "x" + std::to_string(r.height);
}

// The seconds' marks under a graph: every 5, 10, 20 or 30 s.
[[nodiscard]] double seconds_step(const double seconds) {
    for (const double step : {5.0, 10.0, 20.0, 30.0, 60.0})
        if (seconds / step <= 10.0) return step;
    return 120.0;
}

// An RGBA picture drawn into.
struct Canvas {
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba;

    Canvas(const int w, const int h, const std::uint32_t background) : width(w), height(h), rgba(static_cast<std::size_t>(w) * h * 4) {
        for (std::size_t i = 0; i < rgba.size(); i += 4) {
            rgba[i] = static_cast<std::uint8_t>(background >> 16);
            rgba[i + 1] = static_cast<std::uint8_t>(background >> 8);
            rgba[i + 2] = static_cast<std::uint8_t>(background);
            rgba[i + 3] = 255;
        }
    }
    void blend(const int x, const int y, const std::uint32_t rgb, const float alpha) {
        if (x < 0 || y < 0 || x >= width || y >= height || alpha <= 0.0f) return;
        auto* p = &rgba[(static_cast<std::size_t>(y) * width + x) * 4];
        const float a = (std::min)(alpha, 1.0f);
        const std::uint8_t c[3] = {static_cast<std::uint8_t>(rgb >> 16), static_cast<std::uint8_t>(rgb >> 8), static_cast<std::uint8_t>(rgb)};
        for (int k = 0; k < 3; ++k) p[k] = static_cast<std::uint8_t>(std::lround(p[k] + (c[k] - p[k]) * a));
    }
    void fill(int x0, int y0, int x1, int y1, const std::uint32_t rgb, const float alpha = 1.0f) {
        x0 = (std::max)(x0, 0), y0 = (std::max)(y0, 0), x1 = (std::min)(x1, width), y1 = (std::min)(y1, height);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) blend(x, y, rgb, alpha);
    }
};

// UTF-8 to code points (a broken byte as '?').
[[nodiscard]] std::vector<int> code_points(const std::string_view text) {
    std::vector<int> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i]);
        int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (extra < 0 || (extra > 0 && i + static_cast<std::size_t>(extra) >= text.size())) {
            out.push_back('?');
            ++i;
            continue;
        }
        int point = extra == 0 ? c : extra == 1 ? (c & 0x1F) : extra == 2 ? (c & 0x0F) : (c & 0x07);
        for (int k = 1; k <= extra; ++k) point = (point << 6) | (static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]) & 0x3F);
        out.push_back(point);
        i += static_cast<std::size_t>(extra) + 1;
    }
    return out;
}

// A system font's glyphs drawn into the canvas (none: no text).
class Font {
public:
    Font() {
#ifdef OPENRTS_GRAPH_TEXT
        const auto file = core::system_font_file({"segoeui.ttf", "Segoe UI", "arial.ttf", "Arial", "tahoma.ttf", "DejaVuSans.ttf"});
        if (!file) return;
        std::ifstream in(std::filesystem::path(std::u8string(file->begin(), file->end())), std::ios::binary);
        data_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        const auto* bytes = reinterpret_cast<const unsigned char*>(data_.data());
        if (data_.empty()) return;
        const int offset = stbtt_GetFontOffsetForIndex(bytes, 0);
        ok_ = offset >= 0 && stbtt_InitFont(&info_, bytes, offset) != 0;
#endif
    }
    [[nodiscard]] bool ok() const noexcept { return ok_; }
    // Its width at `px` pixels a line.
    [[nodiscard]] int width(const std::string_view text, const float px) const {
#ifdef OPENRTS_GRAPH_TEXT
        if (!ok_) return 0;
        const float scale = stbtt_ScaleForPixelHeight(&info_, px);
        float x = 0.0f;
        for (const int point : code_points(text)) {
            int advance = 0, bearing = 0;
            stbtt_GetCodepointHMetrics(&info_, point, &advance, &bearing);
            x += static_cast<float>(advance) * scale;
        }
        return static_cast<int>(std::ceil(x));
#else
        (void)text, (void)px;
        return 0;
#endif
    }
    // At (x, y): the line's top left.
    void draw(Canvas& canvas, const int x, const int y, const std::string_view text, const float px, const std::uint32_t rgb) const {
#ifdef OPENRTS_GRAPH_TEXT
        if (!ok_) return;
        const float scale = stbtt_ScaleForPixelHeight(&info_, px);
        int ascent = 0, descent = 0, gap = 0;
        stbtt_GetFontVMetrics(&info_, &ascent, &descent, &gap);
        const int baseline = y + static_cast<int>(std::lround(static_cast<float>(ascent) * scale));
        float pen = static_cast<float>(x);
        std::vector<unsigned char> glyph;
        for (const int point : code_points(text)) {
            int advance = 0, bearing = 0;
            stbtt_GetCodepointHMetrics(&info_, point, &advance, &bearing);
            int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
            stbtt_GetCodepointBitmapBox(&info_, point, scale, scale, &x0, &y0, &x1, &y1);
            const int w = x1 - x0, h = y1 - y0;
            if (w > 0 && h > 0) {
                glyph.assign(static_cast<std::size_t>(w) * h, 0);
                stbtt_MakeCodepointBitmap(&info_, glyph.data(), w, h, w, scale, scale, point);
                const int left = static_cast<int>(std::lround(pen)) + x0;
                for (int gy = 0; gy < h; ++gy)
                    for (int gx = 0; gx < w; ++gx)
                        canvas.blend(left + gx, baseline + y0 + gy, rgb, glyph[static_cast<std::size_t>(gy) * w + gx] / 255.0f);
            }
            pen += static_cast<float>(advance) * scale;
        }
#else
        (void)canvas, (void)x, (void)y, (void)text, (void)px, (void)rgb;
#endif
    }

private:
    std::string data_;
#ifdef OPENRTS_GRAPH_TEXT
    stbtt_fontinfo info_{};
#endif
    bool ok_ = false;
};

// A series' line: per column (`step` pixels) a 2-pixel run from the last
// column's height to this one's (a gap where there is none).
void draw_line(Canvas& canvas, const std::vector<float>& values, const int left, const int top, const int height, const float top_ms, const int step,
               const std::uint32_t rgb) {
    float last = nan;
    for (std::size_t c = 0; c < values.size(); ++c) {
        const float v = values[c];
        if (std::isnan(v)) {
            last = nan;
            continue;
        }
        const float y = static_cast<float>(top + height) - std::clamp(v / top_ms, 0.0f, 1.0f) * static_cast<float>(height);
        const float from = std::isnan(last) ? y : last;
        const int y0 = static_cast<int>(std::floor((std::min)(from, y))) - 1;
        const int y1 = static_cast<int>(std::ceil((std::max)(from, y))) + 1;
        const int x = left + static_cast<int>(c) * step;
        canvas.fill(x, y0, x + 2, y1, rgb);
        canvas.fill(x, static_cast<int>(std::lround(y)) - 1, x + step + 1, static_cast<int>(std::lround(y)) + 1, rgb);
        last = y;
    }
}

// The frames' band: each column from its shortest frame to its longest.
void draw_band(Canvas& canvas, const BenchmarkGraph& graph, const int left, const int top, const int height, const int step,
               const std::uint32_t rgb) {
    for (std::size_t c = 0; c < graph.frame_ms.size(); ++c) {
        if (std::isnan(graph.frame_ms[c])) continue;
        const auto y_of = [&](const float ms) {
            return static_cast<int>(std::lround(static_cast<float>(top + height) - std::clamp(ms / graph.top_ms, 0.0f, 1.0f) * static_cast<float>(height)));
        };
        const int x = left + static_cast<int>(c) * step;
        canvas.fill(x, y_of(graph.frame_ms[c]) - 1, x + step, y_of(graph.frame_low[c]) + 1, rgb, 0.35f);
    }
}

} // namespace

BenchmarkGraph benchmark_graph(const BenchmarkSeries& s, int columns) {
    columns = (std::max)(columns, 1);
    BenchmarkGraph graph;
    const auto n = static_cast<std::size_t>(columns);
    graph.frame_ms.assign(n, nan);
    graph.frame_low.assign(n, nan);
    graph.frame_mean.assign(n, nan);
    graph.cpu_ms.assign(n, nan);
    graph.gpu_ms.assign(n, nan);
    graph.loading.assign(n, 0);
    double total = 0.0;
    for (const float ms : s.frame_ms) total += (std::max)(ms, 0.0f);
    graph.seconds = total / 1000.0;
    scale_for(graph, s.frame_ms);
    if (total <= 0.0) return graph;
    std::vector<std::uint8_t> loaded(s.frame_ms.size(), 0);
    for (const auto i : s.loading_frames)
        if (i < loaded.size()) loaded[i] = 1;
    // The sums and counts for the means.
    std::vector<double> frame_sum(n, 0.0), cpu_sum(n, 0.0), gpu_sum(n, 0.0);
    std::vector<std::uint32_t> frames(n, 0), cpus(n, 0), gpus(n, 0);
    double t = 0.0;
    for (std::size_t i = 0; i < s.frame_ms.size(); ++i) {
        const auto c = (std::min)(static_cast<std::size_t>(t / total * static_cast<double>(n)), n - 1);
        const float ms = s.frame_ms[i];
        t += (std::max)(ms, 0.0f);
        if (std::isnan(graph.frame_ms[c]) || ms > graph.frame_ms[c]) graph.frame_ms[c] = ms;
        if (std::isnan(graph.frame_low[c]) || ms < graph.frame_low[c]) graph.frame_low[c] = ms;
        frame_sum[c] += ms, ++frames[c];
        if (i < s.cpu_ms.size()) cpu_sum[c] += s.cpu_ms[i], ++cpus[c];
        if (i < s.gpu_ms.size() && s.gpu_ms[i] >= 0.0f) gpu_sum[c] += s.gpu_ms[i], ++gpus[c];
        if (loaded[i]) graph.loading[c] = 1;
    }
    for (std::size_t c = 0; c < n; ++c) {
        if (frames[c] > 0) graph.frame_mean[c] = static_cast<float>(frame_sum[c] / frames[c]);
        if (cpus[c] > 0) graph.cpu_ms[c] = static_cast<float>(cpu_sum[c] / cpus[c]);
        if (gpus[c] > 0) graph.gpu_ms[c] = static_cast<float>(gpu_sum[c] / gpus[c]);
    }
    return graph;
}

bool write_benchmark_graph(const std::filesystem::path& file, const BenchmarkRun& run) {
    if (run.segments.empty()) return false;
    using C = BenchmarkGraphColours;
    constexpr int width = 1200, header = 92, part_height = 252, left = 70, right = 24, plot_height = 176;
    const int height = header + part_height * static_cast<int>(run.segments.size()) + 8;
    Canvas canvas(width, height, C::surface);
    const Font font;
    const auto& first = run.segments.front();
    const auto* scene = benchmark_scene(first.scene);
    const std::string scene_name = scene ? tr(scene->name) : first.scene;
    // The title, the computer, the legend.
    font.draw(canvas, left - 46, 12, run.ab     ? trf("openRTS %s · A/B run on \"High\" \"%s\"", first.version.c_str(), scene_name.c_str())
                                     : run.full ? trf("openRTS %s · full benchmark \"%s\"", first.version.c_str(), scene_name.c_str())
                                                : trf("openRTS %s · benchmark \"%s\"", first.version.c_str(), scene_name.c_str()),
              21.0f, C::text);
    std::string computer = first.cpu + " · " + first.gpu + " · " + first.api;
    if (!first.driver.empty()) computer += " " + first.driver;
    computer += " · " + first.date;
    font.draw(canvas, left - 46, 40, computer, 15.0f, C::faint);
    {
        int x = left - 46;
        const std::pair<std::uint32_t, const char*> legend[] = {
            {C::frame, tr("the frame's time (the band: the shortest to the longest)")}, {C::cpu, tr("the processor's time")}, {C::gpu, tr("the video card's time")}, {C::loading, tr("loading or compiling")}};
        for (const auto& [colour, label] : legend) {
            canvas.fill(x, 68, x + 12, 80, colour);
            font.draw(canvas, x + 18, 64, label, 15.0f, C::text);
            x += 18 + (std::max)(font.width(label, 15.0f), 60) + 24;
        }
    }
    const int plot_width = width - left - right;
    for (std::size_t p = 0; p < run.segments.size(); ++p) {
        const auto& r = run.segments[p];
        const int top = header + static_cast<int>(p) * part_height;
        const int plot_top = top + 52;
        canvas.fill(left - 46, top + 4, width - right, top + 5, C::grid);
        font.draw(canvas, left - 46, top + 10, part_title(run, r), 17.0f, C::text);
        font.draw(canvas, left - 46, top + 31, numbers_line(r), 15.0f, C::faint);
        // A column every 2 pixels: the means smooth enough to read.
        constexpr int step_px = 2;
        const auto graph = benchmark_graph(r.series, plot_width / step_px);
        // The scale's lines and their numbers; 60 FPS dashed.
        for (float ms = 0.0f; ms <= graph.top_ms + 1e-3f; ms += graph.step_ms) {
            const int y = plot_top + plot_height - static_cast<int>(std::lround(ms / graph.top_ms * plot_height));
            canvas.fill(left, y, left + plot_width, y + 1, C::grid);
            const auto label = graph.step_ms < 1.0f ? trf("%.1f ms", ms) : trf("%.0f ms", ms);
            font.draw(canvas, left - 8 - font.width(label, 13.0f), y - 8, label, 13.0f, C::faint);
        }
        if (constexpr float sixty = 1000.0f / 60.0f; sixty < graph.top_ms) {
            const int y = plot_top + plot_height - static_cast<int>(std::lround(sixty / graph.top_ms * plot_height));
            for (int x = left; x < left + plot_width; x += 8) canvas.fill(x, y, x + 4, y + 1, C::faint);
            font.draw(canvas, left + plot_width - font.width("60 FPS", 13.0f), y - 17, "60 FPS", 13.0f, C::faint);
        }
        draw_band(canvas, graph, left, plot_top, plot_height, step_px, C::frame);
        draw_line(canvas, graph.gpu_ms, left, plot_top, plot_height, graph.top_ms, step_px, C::gpu);
        draw_line(canvas, graph.cpu_ms, left, plot_top, plot_height, graph.top_ms, step_px, C::cpu);
        draw_line(canvas, graph.frame_mean, left, plot_top, plot_height, graph.top_ms, step_px, C::frame);
        // The frames that loaded or compiled something, under the axis.
        for (std::size_t c = 0; c < graph.loading.size(); ++c) {
            const int x = left + static_cast<int>(c) * step_px;
            if (graph.loading[c]) canvas.fill(x, plot_top + plot_height + 2, x + step_px, plot_top + plot_height + 8, C::loading);
        }
        // The seconds.
        const double step = seconds_step(graph.seconds);
        for (double s = 0.0; graph.seconds > 0.0 && s <= graph.seconds + 1e-6; s += step) {
            const int x = left + static_cast<int>(std::lround(s / graph.seconds * (plot_width - 1)));
            canvas.fill(x, plot_top + plot_height, x + 1, plot_top + plot_height + 10, C::faint);
            const auto label = trf("%.0f s", s);
            font.draw(canvas, (std::min)(x - font.width(label, 13.0f) / 2, left + plot_width - font.width(label, 13.0f)), plot_top + plot_height + 11,
                      label, 13.0f, C::faint);
        }
    }
    const auto png = formats::encode_png(static_cast<std::uint32_t>(canvas.width), static_cast<std::uint32_t>(canvas.height), canvas.rgba);
    if (png.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(png.data(), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(out);
}

#ifdef OPENRTS_HAS_IMGUI
void draw_benchmark_graph(const BenchmarkResult& result, const float width, const float height, BenchmarkGraph& cache) {
    using C = BenchmarkGraphColours;
    if (result.series.frame_ms.empty()) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width);
        ImGui::TextDisabled("%s", tr("No frame times kept for this result (an older benchmark's): no graph."));
        ImGui::PopTextWrapPos();
        return;
    }
    const auto colour = [](const std::uint32_t rgb, const int alpha = 255) {
        return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, alpha);
    };
    auto* list = ImGui::GetWindowDrawList();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float line = ImGui::GetTextLineHeight();
    ImGui::Dummy({width, height});
    const float left = at.x + ImGui::CalcTextSize("000 ms").x + 8.0f;
    const float right = at.x + width - 4.0f;
    // The legend on top, wrapped to the width.
    float x = at.x, y = at.y;
    const std::pair<std::uint32_t, const char*> legend[] = {
        {C::frame, tr("the frame's time (the band: the shortest to the longest)")}, {C::cpu, tr("the processor's time")}, {C::gpu, tr("the video card's time")}, {C::loading, tr("loading or compiling")}};
    for (const auto& [rgb, label] : legend) {
        const float item = line * 0.8f + 6.0f + ImGui::CalcTextSize(label).x + 16.0f;
        if (x > at.x && x + item > at.x + width) {
            x = at.x;
            y += line + 2.0f;
        }
        list->AddRectFilled({x, y + line * 0.15f}, {x + line * 0.7f, y + line * 0.85f}, colour(rgb));
        list->AddText({x + line * 0.8f + 6.0f, y}, ImGui::GetColorU32(ImGuiCol_Text), label);
        x += item;
    }
    const float plot_top = y + line + 8.0f;
    const float plot_bottom = at.y + height - line - 12.0f;
    if (plot_bottom - plot_top < 20.0f || right - left < 40.0f) return;
    list->AddRectFilled({left, plot_top}, {right, plot_bottom}, colour(C::surface));
    constexpr float step_px = 2.0f;
    const int columns = (std::max)(static_cast<int>((right - left) / step_px), 1);
    if (cache.frame_ms.size() != static_cast<std::size_t>(columns)) cache = benchmark_graph(result.series, columns);
    const auto& graph = cache;
    const float plot_height = plot_bottom - plot_top;
    const auto y_of = [&](const float ms) { return plot_bottom - std::clamp(ms / graph.top_ms, 0.0f, 1.0f) * plot_height; };
    const ImU32 faint = colour(C::faint);
    for (float ms = 0.0f; ms <= graph.top_ms + 1e-3f; ms += graph.step_ms) {
        const float ly = y_of(ms);
        list->AddLine({left, ly}, {right, ly}, colour(C::grid));
        const auto label = graph.step_ms < 1.0f ? trf("%.1f ms", ms) : trf("%.0f ms", ms);
        list->AddText({left - 6.0f - ImGui::CalcTextSize(label.c_str()).x, ly - line * 0.5f}, faint, label.c_str());
    }
    if (constexpr float sixty = 1000.0f / 60.0f; sixty < graph.top_ms) {
        const float ly = y_of(sixty);
        for (float lx = left; lx < right; lx += 8.0f) list->AddLine({lx, ly}, {(std::min)(lx + 4.0f, right), ly}, faint);
        list->AddText({right - ImGui::CalcTextSize("60 FPS").x - 2.0f, ly - line - 1.0f}, faint, "60 FPS");
    }
    // A series as polylines, broken where a column has none.
    std::vector<ImVec2> points;
    const auto series = [&](const std::vector<float>& values, const std::uint32_t rgb) {
        points.clear();
        const auto flush = [&] {
            if (points.size() >= 2) list->AddPolyline(points.data(), static_cast<int>(points.size()), colour(rgb), ImDrawFlags_None, 1.5f);
            points.clear();
        };
        for (std::size_t c = 0; c < values.size(); ++c) {
            if (std::isnan(values[c])) {
                flush();
                continue;
            }
            points.push_back({left + (static_cast<float>(c) + 0.5f) * step_px, y_of(values[c])});
        }
        flush();
    };
    // The frames' band: each column's shortest to its longest.
    for (std::size_t c = 0; c < graph.frame_ms.size(); ++c) {
        if (std::isnan(graph.frame_ms[c])) continue;
        const float cx = left + static_cast<float>(c) * step_px;
        list->AddRectFilled({cx, y_of(graph.frame_ms[c]) - 0.5f}, {cx + step_px, y_of(graph.frame_low[c]) + 0.5f}, colour(C::frame, 90));
    }
    series(graph.gpu_ms, C::gpu);
    series(graph.cpu_ms, C::cpu);
    series(graph.frame_mean, C::frame);
    for (std::size_t c = 0; c < graph.loading.size(); ++c) {
        const float cx = left + static_cast<float>(c) * step_px;
        if (graph.loading[c]) list->AddRectFilled({cx, plot_bottom + 1.0f}, {cx + step_px, plot_bottom + 6.0f}, colour(C::loading));
    }
    const double step = seconds_step(graph.seconds);
    for (double s = 0.0; graph.seconds > 0.0 && s <= graph.seconds + 1e-6; s += step) {
        const float lx = left + static_cast<float>(s / graph.seconds) * (right - left - 1.0f);
        list->AddLine({lx, plot_bottom}, {lx, plot_bottom + 6.0f}, faint);
        const auto label = trf("%.0f s", s);
        const float w = ImGui::CalcTextSize(label.c_str()).x;
        list->AddText({(std::min)(lx - w * 0.5f, right - w), plot_bottom + 7.0f}, faint, label.c_str());
    }
}
#endif

} // namespace openrts::viewer
