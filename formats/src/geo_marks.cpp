// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/formats/geo_marks.hpp>

#include "cp1251.hpp"
#include "xml_reader.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <utility>

#include <openrts/core/zip_archive.hpp>

namespace openrts::formats {
namespace {

using detail::XmlReader;
using Event = XmlReader::Event;

[[nodiscard]] bool space(const char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

[[nodiscard]] std::string lower(const std::string_view text) {
    std::string out(text);
    for (auto& c : out)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return out;
}

[[nodiscard]] std::string_view trimmed(std::string_view text) {
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    while (!text.empty() && space(text.back())) text.remove_suffix(1);
    return text;
}

// A name in one line: the ends off, each run of white space one blank.
[[nodiscard]] std::string one_line(const std::string_view text) {
    std::string out;
    for (const char c : trimmed(text)) {
        const bool blank = static_cast<unsigned char>(c) < 0x20 || c == ' ';
        if (!blank) out += c;
        else if (!out.empty() && out.back() != ' ') out += ' ';
    }
    return out;
}

// A whole number of the text, or none ("NaN", "12,5" and "12x" are none).
[[nodiscard]] std::optional<double> number(std::string_view text) {
    text = trimmed(text);
    if (text.starts_with('+')) text.remove_prefix(1);
    double value = 0.0;
    const auto [end, failed] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (failed != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) return std::nullopt;
    return value;
}

[[nodiscard]] std::optional<GeoPoint> place(const std::optional<double> latitude, const std::optional<double> longitude) {
    if (!latitude || !longitude || std::abs(*latitude) > 90.0 || std::abs(*longitude) > 180.0) return std::nullopt;
    return GeoPoint{.latitude = *latitude, .longitude = *longitude};
}

[[nodiscard]] std::optional<std::uint32_t> hex(const std::string_view digits) {
    std::uint32_t value = 0;
    const auto [end, failed] = std::from_chars(digits.data(), digits.data() + digits.size(), value, 16);
    if (failed != std::errc{} || end != digits.data() + digits.size()) return std::nullopt;
    return value;
}

// KML's colour, aabbggrr, as 0xRRGGBB.
[[nodiscard]] std::optional<std::uint32_t> kml_colour(std::string_view text) {
    text = trimmed(text);
    if (text.starts_with('#')) text.remove_prefix(1);
    if (text.size() != 8) return std::nullopt;
    const auto value = hex(text);
    if (!value) return std::nullopt;
    return (*value & 0xFF) << 16 | (*value & 0xFF00) | ((*value >> 16) & 0xFF);
}

// A GPX extension's: #rrggbb, #aarrggbb, or one of Garmin's names.
[[nodiscard]] std::optional<std::uint32_t> gpx_colour(std::string_view text) {
    text = trimmed(text);
    static constexpr std::pair<std::string_view, std::uint32_t> names[] = {
        {"black", 0x000000}, {"darkred", 0x8B0000}, {"darkgreen", 0x006400}, {"darkyellow", 0xB5B820}, {"darkblue", 0x00008B},
        {"darkmagenta", 0x8B008B}, {"darkcyan", 0x008B8B}, {"lightgray", 0xD3D3D3}, {"darkgray", 0x8A8A8A}, {"red", 0xFF0000},
        {"green", 0x00B000}, {"yellow", 0xFFFF00}, {"blue", 0x0000FF}, {"magenta", 0xFF00FF}, {"cyan", 0x00FFFF}, {"white", 0xFFFFFF},
    };
    const auto low = lower(text);
    for (const auto& [name, colour] : names)
        if (low == name) return colour;
    if (text.starts_with('#')) text.remove_prefix(1);
    if (text.size() != 6 && text.size() != 8) return std::nullopt;
    const auto value = hex(text);
    if (!value) return std::nullopt;
    return *value & 0xFFFFFF;
}

[[nodiscard]] std::string utf16_to_utf8(const std::string_view bytes, const bool big_endian) {
    std::string out;
    out.reserve(bytes.size());
    const auto unit = [&](const std::size_t i) {
        const auto a = static_cast<unsigned char>(bytes[i]), b = static_cast<unsigned char>(bytes[i + 1]);
        return static_cast<std::uint32_t>(big_endian ? a << 8 | b : b << 8 | a);
    };
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        auto c = unit(i);
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < bytes.size()) {
            const auto low = unit(i + 2);
            if (low >= 0xDC00 && low < 0xE000) {
                c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        detail::put_utf8(out, c);
    }
    return out;
}

// The declaration's encoding ("" none given).
[[nodiscard]] std::string declared_encoding(const std::string_view text) {
    if (!text.starts_with("<?xml")) return {};
    const auto declaration = text.substr(0, text.find("?>"));
    const auto at = declaration.find("encoding");
    if (at == std::string_view::npos) return {};
    const auto open = declaration.find_first_of("\"'", at);
    if (open == std::string_view::npos) return {};
    const auto close = declaration.find(declaration[open], open + 1);
    if (close == std::string_view::npos) return {};
    return lower(declaration.substr(open + 1, close - open - 1));
}

// The bytes as UTF-8 (`held` when they were anything else); false: an
// encoding that is not read, its name in `unknown`.
[[nodiscard]] bool to_utf8(std::string_view& text, std::string& held, std::string& unknown) {
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    } else if (text.starts_with("\xFF\xFE") || text.starts_with(std::string_view("<\0", 2))) {
        held = utf16_to_utf8(text.substr(text.front() == '<' ? 0 : 2), false);
        text = held;
        return true;
    } else if (text.starts_with("\xFE\xFF") || text.starts_with(std::string_view("\0<", 2))) {
        held = utf16_to_utf8(text.substr(text.front() == '\0' ? 0 : 2), true);
        text = held;
        return true;
    }
    const auto encoding = declared_encoding(text);
    const bool cyrillic = encoding == "windows-1251" || encoding == "cp1251" || encoding == "cp-1251" || encoding == "win-1251";
    if (!cyrillic && detail::valid_utf8(text)) return true;
    // Said to be UTF-8 and is not: the Cyrillic Windows saved it so.
    if (cyrillic || encoding.empty() || encoding == "utf-8" || encoding == "utf8") {
        held = detail::cp1251_to_utf8(text);
        text = held;
        return true;
    }
    unknown = encoding;
    return false;
}

struct Style {
    std::optional<std::uint32_t> line, icon;
};

// Reads the document. Each function named after an element is called at
// its start and reads up to its end; false: the reader failed, or a limit
// is passed.
class Document {
public:
    Document(const std::string_view text, const GeoMarksLimits& limits) : xml_(text, limits.depth), most_points_(limits.points) {}

    GeoMarksResult read() {
        GeoMarksResult result;
        auto event = xml_.next();
        while (event == Event::text) event = xml_.next();
        if (event == Event::start) {
            root_ = std::string(xml_.name());
            folders_.push_back({});
            if (root_ == "gpx") read_ = gpx();
            else if (root_ == "kml") read_ = container(0, true);
            else {
                result.problem = GeoMarksProblem::not_marks;
                result.line = xml_.line();
                result.detail = "<" + root_ + ">";
                return result;
            }
        }
        if (!read_) {
            using Failure = XmlReader::Failure;
            const auto failure = xml_.failure();
            result.problem = too_many_                         ? GeoMarksProblem::too_many
                             : failure == Failure::no_element  ? GeoMarksProblem::not_xml
                             : failure == Failure::wrong_end   ? GeoMarksProblem::wrong_end
                             : failure == Failure::cut_short   ? GeoMarksProblem::cut_short
                             : failure == Failure::too_deep    ? GeoMarksProblem::too_deep
                                                               : GeoMarksProblem::broken_tag;
            if (failure != Failure::no_element) result.line = xml_.line();
            result.detail = xml_.detail();
            return result;
        }
        finish();
        if (out_.marks.empty() && out_.lines.empty()) {
            result.problem = out_.network_links > 0 ? GeoMarksProblem::only_links : GeoMarksProblem::empty;
            return result;
        }
        result.marks = std::move(out_);
        return result;
    }

private:
    struct Folder {
        std::string name;
        std::uint32_t parent = 0;
    };
    // A shape of a Placemark.
    struct Shapes {
        std::vector<GeoPoint> points;
        std::vector<std::vector<GeoPoint>> parts;
    };

    // Each element right inside the one just started: `f(name)` reads it whole.
    template <class F> bool children(F&& f) {
        for (;;) {
            switch (xml_.next()) {
            case Event::start:
                if (!f(xml_.name())) return false;
                break;
            case Event::end: return true;
            case Event::text: break;
            case Event::finished:
            case Event::failed: return false;
            }
        }
    }
    bool skip() {
        for (std::size_t deep = 1; deep > 0;) {
            const auto event = xml_.next();
            if (event == Event::start) ++deep;
            else if (event == Event::end) --deep;
            else if (event != Event::text) return false;
        }
        return true;
    }
    // All the text in it, of the elements in it too.
    bool text(std::string& out) {
        out.clear();
        for (std::size_t deep = 1; deep > 0;) {
            const auto event = xml_.next();
            if (event == Event::start) ++deep;
            else if (event == Event::end) --deep;
            else if (event == Event::text) out += xml_.text();
            else return false;
        }
        return true;
    }
    bool line_text(std::string& out) {
        if (!text(scratch_)) return false;
        out = one_line(scratch_);
        return true;
    }

    bool count_point() {
        if (++points_ <= most_points_) return true;
        too_many_ = true;
        return false;
    }
    // A good point put, a bad one counted.
    bool put(std::vector<GeoPoint>& to, const std::optional<GeoPoint>& at) {
        if (!at) {
            ++out_.bad_points;
            return true;
        }
        to.push_back(*at);
        return count_point();
    }

    void add_line(GeoLine line) {
        std::erase_if(line.parts, [](const auto& part) { return part.size() < 2; });
        if (line.parts.empty()) return;
        for (const auto& part : line.parts) out_.line_points += part.size();
        out_.lines.push_back(std::move(line));
    }

    // --- GPX

    [[nodiscard]] std::optional<GeoPoint> gpx_place() const {
        const auto* latitude = xml_.attribute("lat");
        const auto* longitude = xml_.attribute("lon");
        return place(latitude ? number(*latitude) : std::nullopt, longitude ? number(*longitude) : std::nullopt);
    }
    // A colour somewhere in an element's extensions.
    bool extension_colour(std::optional<std::uint32_t>& colour) {
        return children([&](const std::string_view name) {
            const auto low = lower(name);
            if (low == "color" || low == "colour" || low == "displaycolor") {
                if (!text(scratch_)) return false;
                if (!colour) colour = gpx_colour(scratch_);
                return true;
            }
            return extension_colour(colour);
        });
    }
    bool gpx_points(std::vector<GeoPoint>& to, const std::string_view element) {
        return children([&](const std::string_view name) {
            if (name != element) return skip();
            return put(to, gpx_place()) && skip();
        });
    }
    bool gpx() {
        return children([&](const std::string_view name) {
            if (name == "metadata")
                return children([&](const std::string_view inner) { return inner == "name" ? line_text(out_.title) : skip(); });
            if (name == "name") return line_text(out_.title); // GPX 1.0
            if (name == "wpt") {
                GeoMark mark;
                const auto at = gpx_place();
                std::string comment;
                const bool good = children([&](const std::string_view inner) {
                    if (inner == "name") return line_text(mark.name);
                    if (inner == "desc") return text(mark.description);
                    if (inner == "cmt") return text(comment);
                    if (inner == "extensions") return extension_colour(mark.colour);
                    return skip();
                });
                if (!good) return false;
                if (trimmed(mark.description).empty()) mark.description = std::move(comment);
                if (mark.name.empty()) mark.name = one_line(mark.description);
                if (!at) {
                    ++out_.bad_points;
                    return true;
                }
                mark.at = *at;
                out_.marks.push_back(std::move(mark));
                return count_point();
            }
            if (name == "rte" || name == "trk") {
                const bool route = name == "rte";
                GeoLine line;
                if (route) line.parts.emplace_back();
                const bool good = children([&](const std::string_view inner) {
                    if (inner == "name") return line_text(line.name);
                    if (inner == "desc") return text(line.description);
                    if (inner == "extensions") return extension_colour(line.colour);
                    if (route && inner == "rtept") return put(line.parts.front(), gpx_place()) && skip();
                    if (!route && inner == "trkseg") return gpx_points(line.parts.emplace_back(), "trkpt");
                    return skip();
                });
                if (good) add_line(std::move(line));
                return good;
            }
            return skip();
        });
    }

    // --- KML

    // "longitude,latitude[,height]" parted by white space (a blank after a
    // comma, as some programs write it, parts nothing).
    bool coordinates(std::vector<GeoPoint>& to) {
        if (!text(scratch_)) return false;
        const std::string_view all = scratch_;
        std::size_t i = 0;
        for (;;) {
            while (i < all.size() && space(all[i])) ++i;
            if (i >= all.size()) return true;
            std::optional<double> values[2];
            std::size_t field = 0;
            for (;;) {
                const auto from = i;
                while (i < all.size() && !space(all[i]) && all[i] != ',') ++i;
                if (field < 2) values[field] = number(all.substr(from, i - from));
                auto next = i;
                while (next < all.size() && space(all[next])) ++next;
                if (next >= all.size() || all[next] != ',') break;
                i = next + 1;
                while (i < all.size() && space(all[i])) ++i;
                ++field;
            }
            if (!put(to, field >= 1 ? place(values[1], values[0]) : std::nullopt)) return false;
        }
    }
    bool shape_coordinates(std::vector<GeoPoint>& to) {
        return children([&](const std::string_view name) { return name == "coordinates" ? coordinates(to) : skip(); });
    }
    bool ring(std::vector<GeoPoint>& to) {
        if (!shape_coordinates(to)) return false;
        if (to.size() > 2 && (to.front().latitude != to.back().latitude || to.front().longitude != to.back().longitude)) to.push_back(to.front());
        return true;
    }
    // One geometry; `known` false: not one, not read.
    bool geometry(const std::string_view name, Shapes& shapes, bool& known) {
        known = true;
        if (name == "Point") return shape_coordinates(shapes.points);
        if (name == "LineString") return shape_coordinates(shapes.parts.emplace_back());
        if (name == "LinearRing") return ring(shapes.parts.emplace_back());
        if (name == "Polygon")
            return children([&](const std::string_view inner) {
                if (inner != "outerBoundaryIs" && inner != "innerBoundaryIs") return skip();
                return children([&](const std::string_view r) { return r == "LinearRing" ? ring(shapes.parts.emplace_back()) : skip(); });
            });
        if (name == "MultiGeometry" || name == "MultiTrack")
            return children([&](const std::string_view inner) {
                bool one = false;
                if (!geometry(inner, shapes, one)) return false;
                return one || skip();
            });
        if (name == "Track") {
            auto& part = shapes.parts.emplace_back();
            return children([&](const std::string_view inner) {
                if (inner != "coord") return skip();
                if (!text(scratch_)) return false;
                // "longitude latitude height"
                std::string_view rest = trimmed(scratch_);
                std::optional<double> values[2];
                for (auto& value : values) {
                    std::size_t end = 0;
                    while (end < rest.size() && !space(rest[end])) ++end;
                    value = number(rest.substr(0, end));
                    rest = trimmed(rest.substr(end));
                }
                return put(part, place(values[1], values[0]));
            });
        }
        known = false;
        return true;
    }

    bool style(Style& to) {
        return children([&](const std::string_view name) {
            const bool line = name == "LineStyle", icon = name == "IconStyle";
            if (!line && !icon) return skip();
            return children([&](const std::string_view inner) {
                if (inner == "color") {
                    if (!text(scratch_)) return false;
                    (line ? to.line : to.icon) = kml_colour(scratch_);
                    return true;
                }
                if (inner == "Icon") ++out_.icons;
                return skip();
            });
        });
    }
    // A StyleMap: the style of its "normal" pair (by address, or its own).
    bool style_map(std::string& normal, Style& own) {
        return children([&](const std::string_view name) {
            if (name != "Pair") return skip();
            std::string key, url;
            Style inside;
            const bool good = children([&](const std::string_view inner) {
                if (inner == "key") return line_text(key);
                if (inner == "styleUrl") return line_text(url);
                if (inner == "Style") return style(inside);
                return skip();
            });
            if (good && key != "highlight") {
                normal = url;
                own = inside;
            }
            return good;
        });
    }

    bool placemark(const std::uint32_t folder) {
        std::string name, description, url;
        Style own;
        Shapes shapes;
        const bool good = children([&](const std::string_view inner) {
            if (inner == "name") return line_text(name);
            if (inner == "description") return text(description);
            if (inner == "styleUrl") return line_text(url);
            if (inner == "Style") return style(own);
            if (inner == "StyleMap") {
                std::string normal;
                Style inside;
                if (!style_map(normal, inside)) return false;
                if (url.empty()) url = normal;
                if (!own.line) own.line = inside.line;
                if (!own.icon) own.icon = inside.icon;
                return true;
            }
            bool known = false;
            if (!geometry(inner, shapes, known)) return false;
            return known || skip();
        });
        if (!good) return false;
        for (const auto& at : shapes.points) {
            out_.marks.push_back({.name = name, .description = description, .at = at, .colour = own.icon, .folder = folder});
            mark_styles_.push_back(url);
        }
        const auto lines = out_.lines.size();
        add_line({.name = std::move(name), .description = std::move(description), .colour = own.line, .folder = folder, .parts = std::move(shapes.parts)});
        if (out_.lines.size() > lines) line_styles_.push_back(std::move(url));
        return true;
    }

    // kml, Document, Folder: `folder` its own number; `outer`: the
    // document itself (its name is the title, not a folder's).
    bool container(const std::uint32_t folder, const bool outer) {
        return children([&](const std::string_view name) {
            if (name == "name") return line_text(outer ? out_.title : folders_[folder].name);
            if (name == "Placemark") return placemark(folder);
            if (name == "Document" && outer) return container(folder, true);
            if (name == "Folder" || name == "Document") {
                folders_.push_back({.name = {}, .parent = folder});
                return container(static_cast<std::uint32_t>(folders_.size() - 1), false);
            }
            if (name == "Style") {
                const auto* id = xml_.attribute("id");
                const auto key = id ? *id : std::string();
                Style read;
                if (!style(read)) return false;
                if (!key.empty()) styles_[key] = read;
                return true;
            }
            if (name == "StyleMap") {
                const auto* id = xml_.attribute("id");
                const auto key = id ? *id : std::string();
                std::string normal;
                Style inside;
                if (!style_map(normal, inside)) return false;
                if (!key.empty()) {
                    styles_[key] = inside;
                    if (!normal.empty()) maps_[key] = normal;
                }
                return true;
            }
            if (name == "NetworkLink") ++out_.network_links;
            else if (name == "GroundOverlay" || name == "ScreenOverlay" || name == "PhotoOverlay") ++out_.pictures;
            return skip();
        });
    }

    // A style by its address: of this file only ("#id"; some programs leave
    // the '#' out), by way of its StyleMap.
    [[nodiscard]] Style style_of(std::string url) const {
        for (int step = 0; step < 4; ++step) {
            if (url.starts_with('#')) url.erase(0, 1);
            const auto map = maps_.find(url);
            if (map == maps_.end()) break;
            url = map->second;
        }
        const auto found = styles_.find(url);
        return found == styles_.end() ? Style{} : found->second;
    }

    void finish() {
        for (std::size_t i = 0; i < mark_styles_.size(); ++i)
            if (auto& mark = out_.marks[i]; !mark.colour && !mark_styles_[i].empty()) mark.colour = style_of(mark_styles_[i]).icon;
        for (std::size_t i = 0; i < line_styles_.size(); ++i)
            if (auto& line = out_.lines[i]; !line.colour && !line_styles_[i].empty()) line.colour = style_of(line_styles_[i]).line;
        // A folder's parents come before it; one without a name is its parent.
        out_.folders.resize(folders_.size());
        for (std::size_t i = 1; i < folders_.size(); ++i) {
            const auto& parent = out_.folders[folders_[i].parent];
            out_.folders[i] = parent.empty() ? folders_[i].name : folders_[i].name.empty() ? parent : parent + " / " + folders_[i].name;
        }
    }

    XmlReader xml_;
    std::size_t most_points_;
    std::size_t points_ = 0;
    bool too_many_ = false;
    bool read_ = false;
    std::string root_;
    std::string scratch_;
    GeoMarks out_;
    std::vector<Folder> folders_;
    std::map<std::string, Style, std::less<>> styles_;
    std::map<std::string, std::string, std::less<>> maps_;
    std::vector<std::string> mark_styles_, line_styles_; // the address of each one's style
};

[[nodiscard]] GeoMarksResult problem(const GeoMarksProblem what, std::string detail = {}) {
    GeoMarksResult result;
    result.problem = what;
    result.detail = std::move(detail);
    return result;
}

[[nodiscard]] const char* problem_text(const GeoMarksProblem what) {
    switch (what) {
    case GeoMarksProblem::none: return "";
    case GeoMarksProblem::not_read: return "the file cannot be read";
    case GeoMarksProblem::too_big: return "the file is too big";
    case GeoMarksProblem::encoding: return "an encoding that is not read";
    case GeoMarksProblem::not_xml: return "not a .gpx or .kml file";
    case GeoMarksProblem::not_marks: return "XML, but neither GPX nor KML";
    case GeoMarksProblem::broken_tag: return "a broken tag";
    case GeoMarksProblem::wrong_end: return "an end tag of another element";
    case GeoMarksProblem::cut_short: return "the file ends too early";
    case GeoMarksProblem::too_deep: return "elements nested too deep";
    case GeoMarksProblem::too_many: return "too many points";
    case GeoMarksProblem::empty: return "no marks and no lines in the file";
    case GeoMarksProblem::only_links: return "only links to the network in the file: they are not loaded";
    case GeoMarksProblem::archive: return "the .kmz archive cannot be read";
    case GeoMarksProblem::no_kml: return "no .kml in the .kmz archive";
    }
    return "";
}

} // namespace

std::string GeoMarksResult::error() const {
    if (ok()) return {};
    std::string out = line > 0 ? "line " + std::to_string(line) + ": " : std::string();
    out += problem_text(problem);
    if (!detail.empty()) out += ": " + detail;
    return out;
}

GeoMarksResult read_geo_marks(const std::string_view bytes, const GeoMarksLimits& limits) {
    if (bytes.size() > limits.bytes) return problem(GeoMarksProblem::too_big);
    auto text = bytes;
    std::string held, unknown;
    if (!to_utf8(text, held, unknown)) return problem(GeoMarksProblem::encoding, unknown);
    return Document(text, limits).read();
}

GeoMarksResult read_geo_marks_file(const std::filesystem::path& file, const GeoMarksLimits& limits) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(file, ec);
    if (ec) return problem(GeoMarksProblem::not_read);
    std::ifstream in(file, std::ios::binary);
    if (!in) return problem(GeoMarksProblem::not_read);
    if (size > limits.bytes) return problem(GeoMarksProblem::too_big);
    char head[4]{};
    in.read(head, sizeof head);
    if (in.gcount() == 4 && std::string_view(head, 4) == std::string_view("PK\x03\x04", 4)) {
        in.close();
        std::string error;
        const auto archive = core::ZipReader::open(file, error);
        if (!archive) return problem(GeoMarksProblem::archive, error);
        for (const auto& entry : archive->entries()) {
            if (!lower(entry.name).ends_with(".kml")) continue;
            if (entry.size > limits.bytes) return problem(GeoMarksProblem::too_big);
            const auto bytes = archive->read(entry, error);
            return bytes ? read_geo_marks(*bytes, limits) : problem(GeoMarksProblem::archive, error);
        }
        return problem(GeoMarksProblem::no_kml);
    }
    in.clear();
    in.seekg(0);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return read_geo_marks(bytes, limits);
}

} // namespace openrts::formats
