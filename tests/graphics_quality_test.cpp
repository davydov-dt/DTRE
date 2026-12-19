// The graphics' short rows (viewer/src/graphics_quality: the game's Esc
// menu): each preset reads as levels that give the preset's settings back,
// the levels step through the presets' values, and every level has a name
// and a sentence.
#include <cctype>
#include <iostream>
#include <set>
#include <string>
#include <string_view>

#include <openrts/ui/text.hpp>

#include "../viewer/src/graphics_quality.hpp"

namespace {

using namespace openrts::viewer;

int failures = 0;

void check(const bool condition, const std::string& what) {
    if (!condition) {
        ++failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

// Words in it (a level "1200 m" has; "openRTS" too, kept as it is).
bool has_words(const std::string_view text) {
    for (const char c : text) {
        if (std::isalpha(static_cast<unsigned char>(c))) return true;
    }
    return false;
}

} // namespace

int main() {
    // The rows' texts reach tr() as variables (the text test's scan does
    // not see them): each has its Russian.
    std::set<std::string_view> known;
    for (const auto& [english, russian] : openrts::ui::russian_texts()) known.insert(english);
    const auto translated = [&known](const std::string_view text) {
        check(!has_words(text) || text == "openRTS" || known.contains(text), "no Russian for \"" + std::string(text) + "\"");
    };
    for (int r = 0; r < quality_row_count; ++r) {
        const auto row = static_cast<QualityRow>(r);
        translated(quality_row_label(row));
        for (int level = 0; level < quality_level_count(row); ++level) {
            translated(quality_level_name(row, level));
            translated(quality_level_about(row, level));
        }
    }

    // A preset's levels written back change nothing: a level is a preset's values.
    for (int p = 0; p < graphics_preset_count; ++p) {
        GraphicsSettings preset;
        apply_graphics_preset(preset, static_cast<GraphicsPreset>(p));
        for (int r = 0; r < quality_row_count; ++r) {
            const auto row = static_cast<QualityRow>(r);
            auto copy = preset;
            set_quality_level(copy, row, quality_level(preset, row));
            check(copy == preset, "preset " + std::to_string(p) + ", row " + std::to_string(r) + ": its level gives it back");
        }
    }
    // The presets step up the rows.
    GraphicsSettings low, ultra, burning;
    apply_graphics_preset(low, GraphicsPreset::low);
    apply_graphics_preset(ultra, GraphicsPreset::ultra);
    apply_graphics_preset(burning, GraphicsPreset::watt_burning);
    check(quality_level(low, QualityRow::shadows) == 1, "Low: shadows Low");
    check(quality_level(ultra, QualityRow::shadows) == 3, "Ultra: shadows High (500 m)");
    check(quality_level(burning, QualityRow::shadows) == 4, "Burning watts: shadows Ultra (1000 m)");
    check(quality_level(low, QualityRow::occlusion) == 0, "Low: no ambient occlusion");
    check(quality_level(burning, QualityRow::rays) == 3, "Burning watts: every ray");
    check(quality_level(low, QualityRow::draw_distance) == 0 && quality_level(burning, QualityRow::draw_distance) == 4, "draw distance's ends");
    check(quality_level(low, QualityRow::grass) == 1 && quality_level(burning, QualityRow::grass) == 5, "grass's levels");
    // Each level sets what it says, and reads back as itself.
    for (int r = 0; r < quality_row_count; ++r) {
        const auto row = static_cast<QualityRow>(r);
        for (int level = 0; level < quality_level_count(row); ++level) {
            GraphicsSettings settings;
            set_quality_level(settings, row, level);
            check(quality_level(settings, row) == level, "row " + std::to_string(r) + " level " + std::to_string(level) + " reads back");
            check(quality_level_name(row, level) != nullptr && quality_level_about(row, level) != nullptr, "names and sentences");
        }
    }
    GraphicsSettings off;
    set_quality_level(off, QualityRow::shadows, 0);
    check(!off.effects.shadows, "shadows Off");
    set_quality_level(off, QualityRow::rays, 0);
    check(!off.effects.ray_shadows && off.effects.ray_sky == 0 && !off.effects.ray_bounce && !off.effects.ray_reflections, "rays Off");
    set_quality_level(off, QualityRow::textures, 0);
    check(off.texture_size == 3, "textures Low: 256");
    if (failures == 0) std::cout << "graphics quality: ok\n";
    return failures == 0 ? 0 : 1;
}
