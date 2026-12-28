// openrts-sd-convert: old RTS .sd files (shape, cab and exterior blocks) and
// .repaint files (a shape with replaced textures) to their new-format JSON5
// sidecars <name>.sd.json5 / <name>.repaint.json5, with the old file kept.
//
//   openrts-sd-convert <file.sd | file.repaint | folder> [--out <folder>] [--recursive]

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <openrts/core/core.hpp>
#include <openrts/formats/sd_json5.hpp>

namespace {

namespace fs = std::filesystem;

std::string utf8(const fs::path& p) {
    const auto u8 = p.generic_u8string();
    return std::string(u8.begin(), u8.end());
}
fs::path from_utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::string lower(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

bool convert_one(const fs::path& input, const fs::path& out_folder) {
    std::ifstream in(input, std::ios::binary);
    if (!in) {
        std::cerr << "openrts-sd-convert: cannot read " << utf8(input) << '\n';
        return false;
    }
    const std::string bytes(std::istreambuf_iterator<char>(in), {});
    auto name = input.filename();
    name += ".json5";
    const auto target = out_folder.empty() ? input.parent_path() / name : out_folder / name;
    std::error_code ec;
    if (!target.parent_path().empty()) fs::create_directories(target.parent_path(), ec);
    if (lower(utf8(input.extension())) == ".repaint") {
        const auto repaint = openrts::formats::parse_repaint(bytes);
        if (!repaint.ok()) {
            std::cerr << utf8(input) << ": no Repaint block\n";
            return false;
        }
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        const std::string text = openrts::formats::encode_repaint_json5(repaint);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) {
            std::cerr << "openrts-sd-convert: cannot write " << utf8(target) << '\n';
            return false;
        }
        std::cout << utf8(input) << " -> " << utf8(target) << " (repaint)\n";
        return true;
    }
    openrts::formats::SdJson5 data;
    if (const auto shape = openrts::formats::load_shape_description(input); shape.ok()) {
        data.has_shape = true;
        data.shape = *shape.value;
    }
    if (auto cab = openrts::formats::parse_cab_description(bytes); cab.ok()) {
        data.has_cab = true;
        data.cab = std::move(cab);
    }
    auto exterior = openrts::formats::parse_exterior_details(bytes);
    const bool exterior_any = !exterior.interior_parts.empty() || !exterior.animations.empty() || !exterior.doors.empty()
        || !exterior.wagon_objects.empty() || !exterior.ladders.empty() || !exterior.planes.empty() || !exterior.ledges.empty();
    if (exterior_any) {
        data.has_exterior = true;
        data.exterior = std::move(exterior);
    }
    if (!data.has_shape && !data.has_cab && !data.has_exterior) {
        std::cerr << utf8(input) << ": no shape, cab or exterior block\n";
        return false;
    }
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    const std::string text = openrts::formats::encode_sd_json5(data);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!out) {
        std::cerr << "openrts-sd-convert: cannot write " << utf8(target) << '\n';
        return false;
    }
    std::cout << utf8(input) << " -> " << utf8(target) << " (" << (data.has_shape ? "shape " : "") << (data.has_cab ? "cab " : "")
              << (data.has_exterior ? "exterior" : "") << ")\n";
    return true;
}

} // namespace

int main(int argc, char** argv) {
    openrts::core::utf8_console();
    auto args = openrts::core::utf8_arguments(argc, argv);
    if (!args.empty()) args.erase(args.begin());
    fs::path out;
    bool recursive = false;
    std::vector<fs::path> paths;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--out" && i + 1 < args.size()) out = from_utf8(args[++i]);
        else if (args[i] == "--recursive") recursive = true;
        else paths.push_back(from_utf8(args[i]));
    }
    if (paths.empty()) {
        std::cout << "Usage: openrts-sd-convert <file.sd | file.repaint | folder> [--out <folder>] [--recursive]\n";
        return 1;
    }
    std::vector<fs::path> files;
    std::error_code ec;
    const auto is_input = [](const fs::path& p) {
        const auto extension = lower(utf8(p.extension()));
        return extension == ".sd" || extension == ".repaint";
    };
    for (const auto& path : paths) {
        if (fs::is_directory(path, ec)) {
            if (recursive) {
                for (const auto& entry : fs::recursive_directory_iterator(path, ec))
                    if (entry.is_regular_file(ec) && is_input(entry.path())) files.push_back(entry.path());
            } else {
                for (const auto& entry : fs::directory_iterator(path, ec))
                    if (entry.is_regular_file(ec) && is_input(entry.path())) files.push_back(entry.path());
            }
        } else if (fs::is_regular_file(path, ec)) {
            files.push_back(path);
        } else {
            std::cerr << "openrts-sd-convert: no file or folder " << utf8(path) << '\n';
            return 1;
        }
    }
    std::sort(files.begin(), files.end());
    int done = 0, failed = 0;
    for (const auto& file : files) (convert_one(file, out) ? done : failed) += 1;
    std::cout << "sd-to-json5: " << done << " done" << (failed ? ", " + std::to_string(failed) + " failed" : "") << "\n";
    return failed == 0 ? 0 : 1;
}
