// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "start_screen.hpp"

#include <openrts/formats/png_file.hpp>
#include <openrts/project/project.hpp>
#include <openrts/ui/look.hpp>
#include <openrts/ui/text.hpp>

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <system_error>
#include <utility>

namespace openrts::editor {

using ui::tr;
using ui::trf;
namespace look = ui::look;

namespace {

// A project's picture as it is kept: 16:9.
constexpr std::uint32_t picture_width = 480, picture_height = 270;
// How many recent projects the screen shows at most (the File menu has them all).
constexpr int cards_shown = 4;

[[nodiscard]] std::int64_t now_seconds() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

[[nodiscard]] std::filesystem::path path_of(const std::string& utf8) {
    return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
}

[[nodiscard]] std::string utf8_of(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(text.begin(), text.end());
}

// A folder as text the same however it was written (its slashes, the
// case of its Latin letters, a slash at its end).
[[nodiscard]] std::string plain(const std::string& folder) {
    std::string text = utf8_of(path_of(folder).lexically_normal());
    for (char& c : text) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    while (text.size() > 1 && text.back() == '/') text.pop_back();
    return text;
}

// The folder's name in a file's name (FNV-1a of its plain text).
[[nodiscard]] std::string key_of(const std::string& folder) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const char c : plain(folder)) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    char name[24];
    std::snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(hash));
    return name;
}

// The last part of a folder's path ("D:/Projects/kuban" -> "kuban").
[[nodiscard]] std::string folder_name(const std::string& folder) {
    auto path = path_of(folder).lexically_normal();
    if (!path.has_filename()) path = path.parent_path();
    const auto name = utf8_of(path.filename());
    return name.empty() ? folder : name;
}

// How long ago, in a word or two; the date once it is a month.
[[nodiscard]] std::string when_text(const std::int64_t opened, const std::int64_t now) {
    if (opened <= 0) return {};
    const std::int64_t ago = (std::max)(now - opened, std::int64_t{0});
    if (ago < 90) return tr("just now");
    if (ago < 3600) return trf("%d min ago", static_cast<int>(ago / 60));
    if (ago < 86400) return trf("%d h ago", static_cast<int>(ago / 3600));
    if (ago < 2 * 86400) return tr("yesterday");
    if (ago < 31 * 86400) return trf("%d days ago", static_cast<int>(ago / 86400));
    const auto time = static_cast<std::time_t>(opened);
    std::tm day{};
#ifdef _WIN32
    localtime_s(&day, &time);
#else
    localtime_r(&time, &day);
#endif
    char text[32];
    std::snprintf(text, sizeof text, "%02d.%02d.%04d", day.tm_mday, day.tm_mon + 1, day.tm_year + 1900);
    return text;
}

// A file's time as seconds since 1970 (by how long ago it was written).
[[nodiscard]] std::int64_t seconds_of(const std::filesystem::file_time_type written) {
    const auto ago = std::chrono::duration_cast<std::chrono::seconds>(std::filesystem::file_time_type::clock::now() - written).count();
    return now_seconds() - static_cast<std::int64_t>(ago);
}

// Base64 text as the bytes it stands for (what is not of its alphabet skipped).
[[nodiscard]] std::string from_base64(const std::string& text) {
    std::string bytes;
    bytes.reserve(text.size() / 4 * 3);
    std::uint32_t held = 0;
    int bits = 0;
    for (const char c : text) {
        std::uint32_t six = 0;
        if (c >= 'A' && c <= 'Z') six = static_cast<std::uint32_t>(c - 'A');
        else if (c >= 'a' && c <= 'z') six = static_cast<std::uint32_t>(c - 'a') + 26;
        else if (c >= '0' && c <= '9') six = static_cast<std::uint32_t>(c - '0') + 52;
        else if (c == '+') six = 62;
        else if (c == '/') six = 63;
        else continue;
        held = (held << 6) | six;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<char>((held >> bits) & 0xFFu));
        }
    }
    return bytes;
}

// The middle 16:9 of an image made picture_width x picture_height: each
// of its pixels the mean of those it covers.
[[nodiscard]] std::vector<std::uint8_t> small_picture(const formats::PngImage& image) {
    const std::uint64_t w = image.width, h = image.height;
    if (w == 0 || h == 0 || image.pixels.size() < w * h * 4) return {};
    std::uint64_t cut_w = w, cut_h = h;
    if (w * 9 > h * 16) cut_w = (std::max<std::uint64_t>)(h * 16 / 9, 1);
    else cut_h = (std::max<std::uint64_t>)(w * 9 / 16, 1);
    const std::uint64_t x0 = (w - cut_w) / 2, y0 = (h - cut_h) / 2;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(picture_width) * picture_height * 4);
    for (std::uint64_t y = 0; y < picture_height; ++y) {
        const std::uint64_t from_y = y0 + y * cut_h / picture_height;
        const std::uint64_t to_y = (std::min)((std::max)(y0 + (y + 1) * cut_h / picture_height, from_y + 1), h);
        for (std::uint64_t x = 0; x < picture_width; ++x) {
            const std::uint64_t from_x = x0 + x * cut_w / picture_width;
            const std::uint64_t to_x = (std::min)((std::max)(x0 + (x + 1) * cut_w / picture_width, from_x + 1), w);
            std::uint32_t sum[3] = {0, 0, 0}, count = 0;
            for (std::uint64_t sy = from_y; sy < to_y; ++sy) {
                const std::uint8_t* pixel = image.pixels.data() + static_cast<std::size_t>((sy * w + from_x) * 4);
                for (std::uint64_t sx = from_x; sx < to_x; ++sx, pixel += 4) {
                    sum[0] += pixel[0];
                    sum[1] += pixel[1];
                    sum[2] += pixel[2];
                    ++count;
                }
            }
            std::uint8_t* to = out.data() + static_cast<std::size_t>((y * picture_width + x) * 4);
            if (count == 0) count = 1;
            to[0] = static_cast<std::uint8_t>(sum[0] / count);
            to[1] = static_cast<std::uint8_t>(sum[1] / count);
            to[2] = static_cast<std::uint8_t>(sum[2] / count);
            to[3] = 255;
        }
    }
    return out;
}

} // namespace

StartScreen::~StartScreen() {
    if (reader_.joinable()) reader_.join();
    if (keeper_.joinable()) keeper_.join();
}

std::filesystem::path StartScreen::picture_file(const std::string& folder) const {
    return user_data_ / "editor_thumbs" / (key_of(folder) + ".png");
}

void StartScreen::opened(const std::string& folder) {
    times_[folder] = now_seconds();
    cards_read_ = false; // read again: its time, its place in the list
}

void StartScreen::load(const core::json5::Value& value) {
    if (!value.is_object()) return;
    for (const auto& [folder, seconds] : value.members)
        if (seconds.is_number() && seconds.number > 0.0) times_[folder] = static_cast<std::int64_t>(seconds.number);
}

std::string StartScreen::settings_text(const std::vector<std::string>& recent) const {
    std::string text = "{";
    bool first = true;
    for (const auto& folder : recent) {
        const auto it = times_.find(folder);
        if (it == times_.end()) continue;
        text += first ? "" : ", ";
        text += core::json5::quote(folder) + ": " + std::to_string(it->second);
        first = false;
    }
    return text + "}";
}

bool StartScreen::has_picture(const std::string& folder) const {
    if (user_data_.empty()) return false;
    std::error_code ec;
    return std::filesystem::exists(picture_file(folder), ec);
}

bool StartScreen::keep_picture(const std::string& folder, std::string png_base64) {
    if (png_base64.empty() || user_data_.empty() || keeping_.exchange(true)) return false;
    // The last one has ended (it said so last of all): joined at once.
    if (keeper_.joinable()) keeper_.join();
    keeper_ = std::jthread([this, file = picture_file(folder), text = std::move(png_base64)] {
        const auto decoded = formats::decode_png(from_base64(text));
        const auto pixels = decoded.ok() ? small_picture(*decoded.image) : std::vector<std::uint8_t>();
        const auto bytes = pixels.empty() ? std::string() : formats::encode_png(picture_width, picture_height, pixels);
        if (!bytes.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(file.parent_path(), ec);
            // Whole or not at all: written beside it, then put in its place.
            auto part = file;
            part += ".part";
            bool written = false;
            {
                std::ofstream out(part, std::ios::binary);
                out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
                written = out.good();
            }
            if (written) std::filesystem::rename(part, file, ec);
            if (!written || ec) std::filesystem::remove(part, ec);
            else ++pictures_kept_;
        }
        keeping_ = false;
    });
    return true;
}

void StartScreen::read_cards(const std::vector<std::string>& recent) {
    // The last reading still runs (a folder that does not answer): asked
    // again with the next frame.
    if (reading_.exchange(true)) return;
    if (reader_.joinable()) reader_.join();
    cards_of_ = recent;
    cards_read_ = true;
    pictures_seen_ = pictures_kept_.load();
    // At once: the folders' names and what was read of them before; then
    // what their project.json5 and their pictures say, read in the background.
    std::vector<Card> cards;
    for (std::size_t i = 0; i < recent.size() && i < static_cast<std::size_t>(cards_shown); ++i) {
        const auto& folder = recent[i];
        Card card;
        card.folder = folder;
        card.name = folder_name(folder);
        for (auto& old : cards_) {
            if (old.folder != folder) continue;
            // As it was read last, its old picture on it until the new one is read.
            card = std::move(old);
            break;
        }
        if (const auto it = times_.find(folder); it != times_.end()) card.opened = it->second;
        cards.push_back(std::move(card));
    }
    cards_ = std::move(cards);
    if (cards_.empty()) {
        reading_ = false;
        return;
    }
    struct Wanted {
        std::string folder;
        std::filesystem::path picture;
        std::string texture;
        std::int64_t opened = 0;
    };
    std::vector<Wanted> wanted;
    for (const auto& card : cards_)
        wanted.push_back({card.folder, user_data_.empty() ? std::filesystem::path() : picture_file(card.folder),
                          "start:" + key_of(card.folder) + ":" + std::to_string(pictures_seen_), card.opened});
    reader_ = std::jthread([this, wanted = std::move(wanted)] {
        std::vector<Card> read;
        for (const auto& w : wanted) {
            Card card;
            card.folder = w.folder;
            card.name = folder_name(w.folder);
            card.opened = w.opened;
            card.texture = w.texture;
            const auto folder = path_of(w.folder);
            std::error_code ec;
            if (!std::filesystem::is_directory(folder, ec)) {
                card.problem = Problem::no_folder;
            } else {
                std::string error;
                if (const auto loaded = project::load_project(folder, error)) {
                    card.name = loaded->name.empty() ? loaded->id : loaded->name;
                    card.id = loaded->id;
                } else {
                    card.problem = Problem::no_project;
                }
                if (card.opened == 0) {
                    const auto written = std::filesystem::last_write_time(folder / "project.json5", ec);
                    if (!ec) card.opened = seconds_of(written);
                }
            }
            if (!w.picture.empty() && std::filesystem::exists(w.picture, ec)) {
                auto decoded = formats::decode_png_path(w.picture);
                if (decoded.ok() && decoded.image->width > 0 && decoded.image->width <= 2048 && decoded.image->height > 0
                    && decoded.image->height <= 2048
                    && decoded.image->pixels.size() == static_cast<std::size_t>(decoded.image->width) * decoded.image->height * 4) {
                    card.width = decoded.image->width;
                    card.height = decoded.image->height;
                    card.pixels = std::move(decoded.image->pixels);
                }
            }
            read.push_back(std::move(card));
        }
        {
            const std::lock_guard lock(read_mutex_);
            read_ = std::move(read);
        }
        read_ready_ = true;
        reading_ = false;
    });
}

StartScreen::Asked StartScreen::draw(const Frame& frame) {
    Asked asked;
    static const std::vector<std::string> none;
    const auto& recent = frame.recent ? *frame.recent : none;
    if (!cards_read_ || recent != cards_of_ || pictures_seen_ != pictures_kept_.load()) read_cards(recent);
    if (read_ready_.exchange(false)) {
        const std::lock_guard lock(read_mutex_);
        // Each read card over the one of its folder (the list may have changed meanwhile).
        for (auto& read : read_)
            for (auto& card : cards_)
                if (card.folder == read.folder) {
                    card = std::move(read);
                    break;
                }
        read_.clear();
    }
    // No room for it at all: a panel dragged down to a strip.
    if (frame.size.x < look::px(220.0f) || frame.size.y < look::px(120.0f)) return asked;

    const float margin = look::px(14.0f);
    const float rounding = look::px(10.0f);
    const float width = std::floor((std::min)((std::max)(frame.size.x - margin * 2.0f, look::px(200.0f)), look::px(920.0f)));
    const float room = (std::max)(frame.size.y - margin * 2.0f, look::px(90.0f));
    // Little room (a small window): a smaller title, no words under it.
    const bool tight = room < look::px(430.0f);
    const float height = (std::min)(height_ > 0.0f ? height_ : look::px(360.0f), room);
    const ImVec2 at{std::floor(frame.pos.x + (frame.size.x - width) * 0.5f),
                    std::floor(frame.pos.y + (std::max)((frame.size.y - height) * 0.42f, margin))};
    // The picture dimmed under the panel, a soft shadow round it.
    ImDrawList* under = ImGui::GetWindowDrawList();
    under->AddRectFilled(frame.pos, {frame.pos.x + frame.size.x, frame.pos.y + frame.size.y}, IM_COL32(8, 10, 14, 140));
    for (int i = 1; i <= 5; ++i) {
        const float grow = look::px(3.0f) * static_cast<float>(i);
        under->AddRectFilled({at.x - grow, at.y - grow + look::px(5.0f)}, {at.x + width + grow, at.y + height + grow + look::px(5.0f)},
                             IM_COL32(0, 0, 0, 18), rounding + grow);
    }

    ImGui::SetCursorScreenPos(at);
    const float pad_y = look::px(tight ? 14.0f : 18.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, rounding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {look::px(22.0f), pad_y});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, look::colour::panel);
    ImGui::PushStyleColor(ImGuiCol_Border, look::colour::border);
    ImGui::SetNextWindowSizeConstraints({width, 0.0f}, {width, room});
    const bool shown = ImGui::BeginChild("##start_screen", {width, 0.0f},
                                         ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_Borders | ImGuiChildFlags_AlwaysUseWindowPadding,
                                         ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    if (shown) {
        const float inner = ImGui::GetContentRegionAvail().x;
        const ImVec2 top = ImGui::GetCursorScreenPos();
        // The title; at its right the way to put the screen away.
        const look::ButtonLook quiet{.quiet = true};
        const char* close_text = tr("Look at the route");
        const float close_width = look::button_width(look::Icon::close, close_text, quiet);
        ImVec2 title_size{};
        {
            const look::FontScope title(tight ? look::Font::heading : look::Font::title);
            title_size = ImGui::CalcTextSize(tr("Getting started"));
            ImGui::TextUnformatted(tr("Getting started"));
        }
        const bool beside = title_size.x + look::px(16.0f) + close_width <= inner;
        if (beside) {
            const ImVec2 next = ImGui::GetCursorScreenPos();
            ImGui::SetCursorScreenPos({top.x + inner - close_width, std::floor(top.y + (title_size.y - ImGui::GetFrameHeight()) * 0.5f)});
            if (look::button(look::Icon::close, close_text, quiet)) asked.close = true;
            ImGui::SetCursorScreenPos(next);
        }
        if (!tight && !frame.why.empty()) look::hint(frame.why.c_str());
        if (!beside && look::button(look::Icon::close, close_text, quiet)) asked.close = true;
        ImGui::Dummy({0.0f, look::px(tight ? 2.0f : 6.0f)});

        // The three ways to a project: in a row, one under another when narrow.
        const float gap = look::px(12.0f);
        const bool in_row = inner >= look::px(540.0f);
        const float tile_width = in_row ? std::floor((inner - gap * 2.0f) / 3.0f) : inner;
        // Each one's line of words under its title where there is room for it.
        const bool notes = in_row && !tight && tile_width >= look::px(250.0f);
        const ImVec2 tile{tile_width, look::px(notes ? 84.0f : in_row ? 60.0f : 48.0f)};
        if (look::tile_button("##new", look::Icon::file_plus, tr("New project"), notes ? tr("An empty route in a folder of its own") : nullptr, tile))
            asked.new_project = true;
        if (in_row) ImGui::SameLine(0.0f, gap);
        if (look::tile_button("##open", look::Icon::folder, tr("Open project"), notes ? tr("A folder with project.json5") : nullptr, tile))
            asked.open_project = true;
        if (in_row) ImGui::SameLine(0.0f, gap);
        if (look::tile_button("##convert", look::Icon::convert, tr("Convert an RTS route"), notes ? tr("From a route in ROUTES") : nullptr,
                              tile, frame.can_convert))
            asked.convert = true;
        if (!frame.busy.empty()) look::note(look::Icon::clock, frame.busy.c_str(), look::Tone::accent);
        if (!frame.error.empty()) look::note(look::Icon::error, frame.error.c_str(), look::Tone::bad);

        // The recent projects: a picture, the name, when.
        if (!cards_.empty()) {
            const float above = look::px(tight ? 2.0f : 8.0f);
            const int fit = static_cast<int>(std::floor((inner + gap) / (look::px(150.0f) + gap)));
            const int count = std::clamp(fit, 1, (std::min)(cards_shown, static_cast<int>(cards_.size())));
            float card_width =
                std::floor((std::min)((inner - gap * static_cast<float>(count - 1)) / static_cast<float>(count), look::px(236.0f)));
            // The row's titles in as many lines as its longest needs.
            const auto lines_at = [&](const float width) {
                int lines = 1;
                for (int i = 0; i < count; ++i)
                    lines = (std::max)(lines, look::picture_card_lines(cards_[static_cast<std::size_t>(i)].name.c_str(), width));
                return lines;
            };
            int title_lines = lines_at(card_width);
            // Lower cards where the panel is low: a smaller picture, then the
            // titles in one line. No room even for those (a strip of a
            // picture): the recent ones are in the Open project dialog.
            const float head = above + ImGui::GetStyle().ItemSpacing.y * 2.0f + ImGui::GetTextLineHeight() + look::px(4.0f);
            const float left = room - (ImGui::GetCursorPosY() + head) - pad_y;
            const float least = (std::min)(look::px(112.0f), card_width);
            if (look::picture_card_height(card_width, title_lines) > left) {
                const auto width_in = [&](const int lines) {
                    return std::floor((left - look::picture_card_height(0.0f, lines)) * 16.0f / 9.0f);
                };
                float fitted = width_in(title_lines);
                if (fitted < least && title_lines > 1) {
                    title_lines = 1;
                    fitted = width_in(1);
                }
                card_width = std::clamp(fitted, least, card_width);
            }
            const bool cards_fit = look::picture_card_height(card_width, title_lines) <= left;
            if (cards_fit) {
                ImGui::Dummy({0.0f, above});
                look::section(tr("Recent projects"), look::Icon::clock);
            }
            const std::int64_t now = now_seconds();
            for (int i = 0; cards_fit && i < count; ++i) {
                Card& card = cards_[static_cast<std::size_t>(i)];
                if (i > 0) ImGui::SameLine(0.0f, gap);
                ImTextureID picture{};
                if (frame.bridge && frame.bridge->picture && !card.pixels.empty() && !card.texture.empty()) {
                    static const std::vector<std::uint8_t> ask;
                    picture = frame.bridge->picture(card.texture, card.width, card.height, ask);
                    if (!picture) picture = frame.bridge->picture(card.texture, card.width, card.height, card.pixels);
                }
                std::string line;
                if (card.problem == Problem::no_folder) line = tr("the folder is not found");
                else if (card.problem == Problem::no_project) line = tr("project.json5 does not read");
                else line = when_text(card.opened, now);
                if (line.empty()) line = card.id;
                ImGui::PushID(i);
                if (look::picture_card("##recent", picture, look::Icon::map, card.name.c_str(), line.c_str(), card_width,
                                       card.problem == Problem::none, title_lines))
                    asked.recent = card.folder;
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
    // As high as what is in it: its place in the next frame.
    height_ = ImGui::GetItemRectSize().y;
    // A click on the picture beside the panel puts the screen away.
    if (frame.picture_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) asked.close = true;
    return asked;
}

} // namespace openrts::editor
