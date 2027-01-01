// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// ImGui's draw data rasterised in software (raster.hpp): triangles with
// their vertices' colours, the font atlas' alpha, clipped, blended over.

#include "raster.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace openrts::tools {
namespace {

struct Atlas {
    const unsigned char* alpha = nullptr;
    int width = 0, height = 0;
};

void raster(const ImDrawData* data, const Atlas& atlas, Picture& out) {
    const int W = out.width, H = out.height;
    for (int l = 0; l < data->CmdListsCount; ++l) {
        const ImDrawList* list = data->CmdLists[l];
        const ImDrawVert* vtx = list->VtxBuffer.Data;
        const ImDrawIdx* idx = list->IdxBuffer.Data;
        for (const auto& cmd : list->CmdBuffer) {
            if (cmd.UserCallback) continue;
            const float cx0 = std::max(0.0f, cmd.ClipRect.x), cy0 = std::max(0.0f, cmd.ClipRect.y);
            const float cx1 = std::min(static_cast<float>(W), cmd.ClipRect.z), cy1 = std::min(static_cast<float>(H), cmd.ClipRect.w);
            for (unsigned int i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const ImDrawVert& a = vtx[cmd.VtxOffset + idx[cmd.IdxOffset + i]];
                const ImDrawVert& b = vtx[cmd.VtxOffset + idx[cmd.IdxOffset + i + 1]];
                const ImDrawVert& c = vtx[cmd.VtxOffset + idx[cmd.IdxOffset + i + 2]];
                const float area = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x);
                if (std::abs(area) < 1e-12f) continue;
                const int x0 = std::max(static_cast<int>(std::floor(std::min({a.pos.x, b.pos.x, c.pos.x}))), static_cast<int>(cx0));
                const int x1 = std::min(static_cast<int>(std::ceil(std::max({a.pos.x, b.pos.x, c.pos.x}))), static_cast<int>(std::ceil(cx1)) - 1);
                const int y0 = std::max(static_cast<int>(std::floor(std::min({a.pos.y, b.pos.y, c.pos.y}))), static_cast<int>(cy0));
                const int y1 = std::min(static_cast<int>(std::ceil(std::max({a.pos.y, b.pos.y, c.pos.y}))), static_cast<int>(std::ceil(cy1)) - 1);
                const auto col = [](const ImU32 v, const int shift) { return static_cast<float>((v >> shift) & 0xFF) / 255.0f; };
                for (int y = y0; y <= y1; ++y) {
                    const float py = static_cast<float>(y) + 0.5f;
                    if (py < cy0 || py >= cy1) continue;
                    for (int x = x0; x <= x1; ++x) {
                        const float px = static_cast<float>(x) + 0.5f;
                        if (px < cx0 || px >= cx1) continue;
                        float w0 = (b.pos.x - px) * (c.pos.y - py) - (b.pos.y - py) * (c.pos.x - px);
                        float w1 = (c.pos.x - px) * (a.pos.y - py) - (c.pos.y - py) * (a.pos.x - px);
                        float w2 = (a.pos.x - px) * (b.pos.y - py) - (a.pos.y - py) * (b.pos.x - px);
                        w0 /= area;
                        w1 /= area;
                        w2 /= area;
                        if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
                        const float u = a.uv.x * w0 + b.uv.x * w1 + c.uv.x * w2;
                        const float v = a.uv.y * w0 + b.uv.y * w1 + c.uv.y * w2;
                        const int tx = std::clamp(static_cast<int>(u * static_cast<float>(atlas.width)), 0, atlas.width - 1);
                        const int ty = std::clamp(static_cast<int>(v * static_cast<float>(atlas.height)), 0, atlas.height - 1);
                        const float tex = static_cast<float>(atlas.alpha[ty * atlas.width + tx]) / 255.0f;
                        const float r = col(a.col, 0) * w0 + col(b.col, 0) * w1 + col(c.col, 0) * w2;
                        const float g = col(a.col, 8) * w0 + col(b.col, 8) * w1 + col(c.col, 8) * w2;
                        const float bl = col(a.col, 16) * w0 + col(b.col, 16) * w1 + col(c.col, 16) * w2;
                        const float al = (col(a.col, 24) * w0 + col(b.col, 24) * w1 + col(c.col, 24) * w2) * tex;
                        if (al <= 0.0f) continue;
                        auto* p = &out.rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(W) + static_cast<std::size_t>(x)) * 4];
                        const auto blend = [&](std::uint8_t& d, const float s) {
                            d = static_cast<std::uint8_t>(std::clamp(s * 255.0f * al + static_cast<float>(d) * (1.0f - al) + 0.5f, 0.0f, 255.0f));
                        };
                        blend(p[0], r);
                        blend(p[1], g);
                        blend(p[2], bl);
                        p[3] = 255;
                    }
                }
            }
        }
    }
}

} // namespace

Picture draw_layout(const diagram::Layout& layout, const int width, const int height, const std::optional<std::array<double, 4>>& view,
                    const std::string& caption, const diagram::LiveState& state) {
    Picture out;
    out.width = width;
    out.height = height;
    out.rgba.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4, 0);
    ImGuiContext* context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    // A big station's lines pass 65536 vertices: 16-bit indices from offsets.
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    io.DisplaySize = {static_cast<float>(width), static_cast<float>(height)};
    io.DeltaTime = 1.0f / 60.0f;
    io.Fonts->AddFontDefault();
    const auto fonts = diagram::add_fonts();
    unsigned char* pixels = nullptr;
    int tw = 0, th = 0;
    io.Fonts->GetTexDataAsAlpha8(&pixels, &tw, &th);
    io.Fonts->SetTexID(static_cast<ImTextureID>(1));
    ImGui::NewFrame();
    ImDrawList* list = ImGui::GetBackgroundDrawList();
    diagram::DrawOptions options;
    options.fonts = &fonts;
    options.yscale = layout.yscale > 0.0 ? static_cast<float>(layout.yscale) : 1.22f;
    options.xscale = layout.xscale > 0.0 ? static_cast<float>(layout.xscale) : 1.0f;
    options.still = true;
    options.view = view;
    const ImU32 bg = options.background;
    list->AddRectFilled({0.0f, 0.0f}, io.DisplaySize, bg);
    float top = 0.0f;
    if (!caption.empty()) {
        list->AddText(fonts.sans_bold ? fonts.sans_bold : ImGui::GetFont(), 18.0f, {12.0f, 8.0f}, IM_COL32(200, 206, 216, 255), caption.c_str());
        top = 32.0f;
    }
    (void)diagram::draw(list, ImRect{{0.0f, top}, {static_cast<float>(width), static_cast<float>(height)}}, layout, state, options);
    ImGui::Render();
    raster(ImGui::GetDrawData(), {pixels, tw, th}, out);
    ImGui::DestroyContext(context);
    return out;
}

} // namespace openrts::tools
