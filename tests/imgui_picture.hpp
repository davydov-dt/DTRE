// The last ImGui frame drawn by the processor into a PNG: how a test's
// windows look, with no window and no graphics card, so nothing of the
// desktop is touched. Only the font's own texture is known; a picture of
// any other is a grey field.

#pragma once

#include <openrts/formats/png_file.hpp>

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace openrts::tests {

inline bool write_imgui_picture(const std::filesystem::path& file, const ImU32 background = IM_COL32(24, 26, 30, 255)) {
    const auto* data = ImGui::GetDrawData();
    if (!data) return false;
    const int width = static_cast<int>(data->DisplaySize.x), height = static_cast<int>(data->DisplaySize.y);
    if (width <= 0 || height <= 0) return false;
    unsigned char* font = nullptr;
    int font_width = 0, font_height = 0;
    ImGui::GetIO().Fonts->GetTexDataAsAlpha8(&font, &font_width, &font_height);
    const auto font_id = ImGui::GetIO().Fonts->TexID;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    const auto channel = [](const ImU32 colour, const int which) { return static_cast<float>((colour >> (which * 8)) & 255u); };
    for (std::size_t i = 0; i < rgba.size(); ++i) rgba[i] = static_cast<std::uint8_t>((background >> ((i % 4) * 8)) & 255u);

    for (const ImDrawList* list : data->CmdLists) {
        for (const auto& command : list->CmdBuffer) {
            if (command.UserCallback) continue;
            const int left = (std::max)(0, static_cast<int>(command.ClipRect.x)), right = (std::min)(width, static_cast<int>(command.ClipRect.z));
            const int top = (std::max)(0, static_cast<int>(command.ClipRect.y)), bottom = (std::min)(height, static_cast<int>(command.ClipRect.w));
            const bool text = command.GetTexID() == font_id;
            for (unsigned int element = 0; element + 2 < command.ElemCount; element += 3) {
                const auto corner = [&](const unsigned int i) -> const ImDrawVert& {
                    return list->VtxBuffer[static_cast<int>(command.VtxOffset + list->IdxBuffer[static_cast<int>(command.IdxOffset + element + i)])];
                };
                const ImDrawVert *a = &corner(0), *b = &corner(1), *c = &corner(2);
                const auto cross = [](const ImVec2 p, const ImVec2 q, const ImVec2 r) { return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x); };
                float area = cross(a->pos, b->pos, c->pos);
                if (area == 0.0f) continue;
                if (area < 0.0f) std::swap(b, c), area = -area;
                // An edge shared by two triangles is of one of them.
                const auto owned = [](const ImVec2 p, const ImVec2 q) { return p.y == q.y ? q.x > p.x : q.y < p.y; };
                const bool ab = owned(a->pos, b->pos), bc = owned(b->pos, c->pos), ca = owned(c->pos, a->pos);
                const int x0 = (std::max)(left, static_cast<int>(std::floor((std::min)({a->pos.x, b->pos.x, c->pos.x}))));
                const int x1 = (std::min)(right, static_cast<int>(std::ceil((std::max)({a->pos.x, b->pos.x, c->pos.x}))));
                const int y0 = (std::max)(top, static_cast<int>(std::floor((std::min)({a->pos.y, b->pos.y, c->pos.y}))));
                const int y1 = (std::min)(bottom, static_cast<int>(std::ceil((std::max)({a->pos.y, b->pos.y, c->pos.y}))));
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        const ImVec2 at{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                        const float wc = cross(a->pos, b->pos, at), wa = cross(b->pos, c->pos, at), wb = cross(c->pos, a->pos, at);
                        if (wa < 0.0f || wb < 0.0f || wc < 0.0f || (wc == 0.0f && !ab) || (wa == 0.0f && !bc) || (wb == 0.0f && !ca)) continue;
                        const float ka = wa / area, kb = wb / area, kc = wc / area;
                        float cover = 1.0f;
                        if (text) {
                            const float u = a->uv.x * ka + b->uv.x * kb + c->uv.x * kc, v = a->uv.y * ka + b->uv.y * kb + c->uv.y * kc;
                            const int tx = std::clamp(static_cast<int>(u * static_cast<float>(font_width)), 0, font_width - 1);
                            const int ty = std::clamp(static_cast<int>(v * static_cast<float>(font_height)), 0, font_height - 1);
                            cover = static_cast<float>(font[ty * font_width + tx]) / 255.0f;
                        }
                        const auto mixed = [&](const int which) { return channel(a->col, which) * ka + channel(b->col, which) * kb + channel(c->col, which) * kc; };
                        const float alpha = mixed(3) / 255.0f * cover;
                        auto* pixel = &rgba[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4];
                        for (int which = 0; which < 3; ++which) {
                            const float over = text ? mixed(which) : 96.0f;
                            pixel[which] = static_cast<std::uint8_t>(std::clamp(static_cast<float>(pixel[which]) * (1.0f - alpha) + over * alpha + 0.5f, 0.0f, 255.0f));
                        }
                    }
                }
            }
        }
    }
    const auto png = formats::encode_png(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), rgba);
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(png.data(), static_cast<std::streamsize>(png.size()));
    return static_cast<bool>(out);
}

} // namespace openrts::tests
