// How RTS samples a cab screen's textures (viewer::screen_texel; the
// renderer's screen sampler repeats so): linear and repeated, an object whose
// UV is one point at the image's corner taking the mix of its four corners.
// With an installation (argument): the 2ЭС4К's MSUD on its ЭПТ page shows the
// page's picture under the page's full-screen frame (testers 2026-12-13: it
// was black, the needles alone on it).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/dllhost/protocol.hpp>
#include <openrts/formats/ace_file.hpp>
#include <openrts/formats/cab_description.hpp>

#include "../viewer/src/cab_screens.hpp"

namespace {

using namespace openrts;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

[[nodiscard]] bool close_to(const float a, const float b, const float within = 1e-4f) { return std::abs(a - b) <= within; }

void test_sampling() {
    // 4 x 4, clear: the top left texel opaque black (the other corners stay
    // clear), (1, 1) white, (2, 1) red.
    std::vector<std::uint8_t> image(4 * 4 * 4, 0);
    const auto set = [&](const int x, const int y, const std::array<std::uint8_t, 4> c) {
        for (int k = 0; k < 4; ++k) image[static_cast<std::size_t>((y * 4 + x) * 4 + k)] = c[static_cast<std::size_t>(k)];
    };
    set(0, 0, {0, 0, 0, 255});
    set(1, 1, {255, 255, 255, 255});
    set(2, 1, {255, 0, 0, 255});
    // A point UV at the corner: the four corners a quarter each (clamped to
    // the edge it was the top left texel, opaque black).
    const auto corner = viewer::screen_texel(image.data(), 4, 4, 0.0f, 0.0f);
    check(close_to(corner[3], 0.25f) && close_to(corner[0], 0.0f), "UV 0 0: the four corners mixed, a quarter covering");
    const auto opposite = viewer::screen_texel(image.data(), 4, 4, 1.0f, 1.0f);
    check(close_to(opposite[3], 0.25f), "UV 1 1: the same corners");
    // A texel's centre: that texel.
    const auto white = viewer::screen_texel(image.data(), 4, 4, 1.5f / 4.0f, 1.5f / 4.0f);
    check(close_to(white[0], 1.0f) && close_to(white[1], 1.0f) && close_to(white[3], 1.0f), "a texel's centre: its colour");
    // Halfway between (1, 1) and (2, 1): half each.
    const auto half = viewer::screen_texel(image.data(), 4, 4, 2.0f / 4.0f, 1.5f / 4.0f);
    check(close_to(half[0], 1.0f) && close_to(half[1], 0.5f) && close_to(half[2], 0.5f) && close_to(half[3], 1.0f), "between two texels: half each");
    // Past the image: the image again.
    const auto again = viewer::screen_texel(image.data(), 4, 4, 1.0f + 1.5f / 4.0f, -1.0f + 1.5f / 4.0f);
    check(close_to(again[0], 1.0f) && close_to(again[2], 1.0f) && close_to(again[3], 1.0f), "past the edges: repeated");
    check(viewer::screen_texel(nullptr, 4, 4, 0.5f, 0.5f)[3] == 0.0f, "no image: nothing");
}

// The screen's colour at (x, y) (0..1 across and down) as the batches draw
// it in turn over a black panel: straight alpha, as RTS blends BlendATex.
std::array<float, 3> colour_at(const std::vector<viewer::ScreenBatch>& batches, const core::Vfs& vfs,
                               std::map<std::string, formats::AceDecodeResult>& textures, const float x, const float y) {
    std::array<float, 3> shown{};
    for (const auto& batch : batches) {
        auto& texture = textures[std::string(batch.texture.key())];
        if (!texture.ok() && texture.error.empty()) {
            texture = formats::decode_ace_rgba(vfs, batch.texture);
            if (!texture.ok() && texture.error.empty()) texture.error = "?";
        }
        if (!texture.ok()) continue;
        const auto& image = *texture.image;
        for (std::size_t v = 0; v + 2 < batch.vertices.size(); v += 3) {
            const auto& a = batch.vertices[v];
            const auto& b = batch.vertices[v + 1];
            const auto& c = batch.vertices[v + 2];
            const float area = (b.local.x - a.local.x) * (c.local.y - a.local.y) - (c.local.x - a.local.x) * (b.local.y - a.local.y);
            if (std::abs(area) < 1e-9f) continue;
            const float wa = ((b.local.x - x) * (c.local.y - y) - (c.local.x - x) * (b.local.y - y)) / area;
            const float wb = ((c.local.x - x) * (a.local.y - y) - (a.local.x - x) * (c.local.y - y)) / area;
            const float wc = 1.0f - wa - wb;
            if (wa < 0.0f || wb < 0.0f || wc < 0.0f) continue;
            const glm::vec2 uv = a.uv * wa + b.uv * wb + c.uv * wc;
            const auto texel = viewer::screen_texel(image.pixels.data(), image.width, image.height, uv.x, uv.y);
            const std::uint32_t tint = a.colour;
            const float rgb[3] = {static_cast<float>(tint & 0xFFu) / 255.0f, static_cast<float>((tint >> 8) & 0xFFu) / 255.0f,
                                  static_cast<float>((tint >> 16) & 0xFFu) / 255.0f};
            const float alpha = batch.blend ? texel[3] * static_cast<float>(tint >> 24) / 255.0f : 1.0f;
            for (std::size_t k = 0; k < 3; ++k) shown[k] = shown[k] * (1.0f - alpha) + texel[k] * rgb[k] * alpha;
        }
    }
    return shown;
}

// The 2ЭС4К's MSUD (display MPSU of CabEPTnew.sd, the 2ЭС4К-084's and -094's
// cab) as its DLL shows the ЭПТ page (its key 9): object 0, the screen's
// picture, at frame 13 (mpsu3e.ace: the page's title bar, two dials, the
// speed scale), the page's root 371 «фон ЭПТ» (a full-screen FRAME, UV 0 0 0
// 0 on mpsu1e.ace, whose top left texel is opaque black and the other
// corners clear) and its needles and figures 372 .. 377; the rest hidden.
void test_2es4k_ept(const std::filesystem::path& root) {
    core::Vfs vfs;
    core::mount_installation(vfs, root, core::load_installation_config(root));
    const auto sd = core::VirtualPath::parse("TRAINS/TRAINSET/mdd_2ES4k-Alias/Cab/CabEPTnew.sd");
    const auto shape = core::VirtualPath::parse("TRAINS/TRAINSET/mdd_2ES4k-Alias/Cab/CabEPTnew.s");
    if (!sd || !shape || !vfs.exists(*sd)) {
        std::cout << "2ES4K cab: not installed, skipped" << std::endl;
        return;
    }
    const auto bytes = vfs.read(*sd);
    check(bytes.has_value(), "CabEPTnew.sd reads");
    if (!bytes) return;
    const auto cab = formats::parse_cab_description(*bytes);
    const formats::CabDisplay* msud = nullptr;
    std::uint32_t last_id = 0;
    for (const auto& d : cab.displays) {
        last_id = (std::max)(last_id, d.id);
        if (d.type == formats::CabDisplayType::screen && d.name == "MPSU") msud = &d;
    }
    check(msud && msud->screen.objects.size() == 383, "the MSUD: 383 objects");
    if (!msud || msud->screen.objects.size() < 378) return;
    check(msud->screen.objects[0].frames.size() == 14, "its picture: 14 frames");
    const auto& page_root = msud->screen.objects[371];
    check(page_root.uv == std::array<float, 4>{0.0f, 0.0f, 0.0f, 0.0f} && page_root.area == std::array<float, 4>{0.0f, 0.0f, 1.0f, 1.0f},
          "«фон ЭПТ»: the whole screen, UV one point at the corner");

    dllhost::CarOutput out;
    out.displays.resize(static_cast<std::size_t>(last_id) + 1); // the other displays dark (State 0)
    out.displays[msud->id].state = 1;
    dllhost::ScreenOutput page;
    page.display = msud->id;
    page.objects.resize(msud->screen.objects.size());
    page.texts.resize(msud->screen.objects.size());
    for (std::size_t k = 0; k < page.objects.size(); ++k) {
        page.objects[k].state = -1;
        for (std::size_t c = 0; c < 4; ++c) page.objects[k].area[c] = msud->screen.objects[k].area[c];
    }
    page.objects[0].state = 13;
    for (std::size_t k = 371; k <= 377; ++k) page.objects[k].state = 0;
    out.screens.push_back(page);

    viewer::CabScreens screens(cab, *shape, &vfs);
    std::vector<viewer::ScreenBatch> batches;
    screens.build(&out, 0.0f, batches);
    std::map<std::string, formats::AceDecodeResult> textures;
    // The title bar «ЭПТ» (grey 154 in the picture) left and right of its
    // word: black a quarter over it, 0.45 (clamped to the edge: 0, black).
    for (const float x : {0.3f, 0.7f}) {
        const auto bar = colour_at(batches, vfs, textures, x, 0.038f);
        std::cout << "  ЭПТ page's title bar at " << x << ": " << bar[0] << ' ' << bar[1] << ' ' << bar[2] << std::endl;
        check(bar[0] > 0.4f && bar[0] < 0.5f && close_to(bar[0], bar[2], 0.02f), "the ЭПТ page's title bar shows under «фон ЭПТ»");
    }
}

} // namespace

int main(int argc, char** argv) {
    test_sampling();
    if (argc > 1) test_2es4k_ept(argv[1]);
    std::cout << (failures ? "FAILED" : "passed") << '\n';
    return failures ? 1 : 0;
}
