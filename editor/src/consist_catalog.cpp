// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/editor/consist_catalog.hpp>

#include <openrts/core/virtual_path.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <sstream>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace openrts::editor {

namespace {

constexpr std::string_view cache_header = "openrts consist catalogue 1";
constexpr const char* section_names[stock_section_count] = {"electric", "diesel", "steam", "passenger", "freight", "other"};
constexpr std::string_view trainset = "TRAINS/TRAINSET/";

std::vector<std::string> words_of(const std::string_view text) {
    std::vector<std::string> words;
    const auto folded = core::fold_case(text);
    std::size_t at = 0;
    while (at < folded.size()) {
        while (at < folded.size() && folded[at] == ' ') ++at;
        auto end = at;
        while (end < folded.size() && folded[end] != ' ') ++end;
        if (end > at) words.push_back(folded.substr(at, end - at));
        at = end;
    }
    return words;
}

// What a card is found by.
std::string searched(const StockCard& card) {
    return core::fold_case(card.item.folder + "/" + card.item.name + " " + card.title);
}

} // namespace

std::string stock_card_path(const StockItem& item) {
    return std::string(trainset) + item.folder + "/" + item.name + (item.engine ? ".eng" : ".wag");
}

namespace {

std::string key_of(const StockItem& item) {
    return (item.engine ? "e/" : "w/") + core::fold_case(item.folder + "/" + item.name);
}

// A car file's stamp: its size and when its file (or the archive holding
// it) was written; "" when it is nowhere.
std::string stamp_of(const core::Vfs& vfs, const core::VirtualPath& path) {
    const auto origin = vfs.origin(path);
    if (!origin) return {};
    std::error_code error;
    const auto written = std::filesystem::last_write_time(origin->location, error);
    return std::to_string(origin->size) + ":" + (error ? std::string("0") : std::to_string(written.time_since_epoch().count()));
}

[[nodiscard]] bool valid_utf8(const std::string_view text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t more = lead < 0x80 ? 0 : (lead >> 5) == 0x6 ? 1 : (lead >> 4) == 0xE ? 2 : (lead >> 3) == 0x1E ? 3 : 4;
        if (more == 4 || i + more >= text.size() + (more == 0 ? 1 : 0)) return false;
        for (std::size_t k = 1; k <= more; ++k)
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) return false;
        i += more + 1;
    }
    return true;
}

void append_utf8(std::string& out, const std::uint32_t code) {
    if (code < 0x80) {
        out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (code >> 6)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xE0 | (code >> 12)));
        out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
}

// A name as UTF-8: a file with no byte order mark keeps its bytes, and an
// ANSI one's are cp1251 (the game's files; formats/cab_description.hpp).
[[nodiscard]] std::string readable(const std::string& text) {
    if (valid_utf8(text)) return text;
    static constexpr std::uint16_t high[64] = {
        0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
        0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0xFFFD, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
        0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
        0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, 0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457};
    std::string out;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        append_utf8(out, byte < 0x80 ? byte : byte < 0xC0 ? high[byte - 0x80] : 0x0410u + (byte - 0xC0u));
    }
    return out;
}

// A text with no tabs or line ends (a field of the cache's line).
std::string one_field(std::string text) {
    for (auto& c : text)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return text;
}

std::vector<std::string_view> fields_of(const std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t at = 0;
    while (true) {
        const auto tab = line.find('\t', at);
        fields.push_back(line.substr(at, tab == std::string_view::npos ? std::string_view::npos : tab - at));
        if (tab == std::string_view::npos) break;
        at = tab + 1;
    }
    return fields;
}

float number_of(const std::string_view text) {
    float value = 0.0f;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

struct Cached {
    std::string stamp;
    StockCard card; // without its item
};

// kind, folder, name, stamp, read, section, length, mass, title: a line a car.
std::map<std::string, Cached> read_cache(const std::filesystem::path& file) {
    std::map<std::string, Cached> cached;
    if (file.empty()) return cached;
    std::ifstream in(file, std::ios::binary);
    std::string line;
    if (!in || !std::getline(in, line)) return cached;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != cache_header) return cached;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto fields = fields_of(line);
        if (fields.size() < 9 || (fields[0] != "e" && fields[0] != "w")) continue;
        Cached entry;
        entry.stamp = std::string(fields[3]);
        entry.card.known = true;
        entry.card.read = fields[4] == "1";
        entry.card.section = stock_section_of(fields[5]).value_or(StockSection::other);
        entry.card.length = number_of(fields[6]);
        entry.card.mass = number_of(fields[7]);
        entry.card.title = std::string(fields[8]);
        cached.emplace(key_of({.folder = std::string(fields[1]), .name = std::string(fields[2]), .engine = fields[0] == "e"}), std::move(entry));
    }
    return cached;
}

std::string cache_line(const StockCard& card, const std::string& stamp) {
    std::ostringstream out;
    out << (card.item.engine ? 'e' : 'w') << '\t' << one_field(card.item.folder) << '\t' << one_field(card.item.name) << '\t' << stamp << '\t' << (card.read ? '1' : '0') << '\t'
        << stock_section_name(card.section) << '\t' << card.length << '\t' << card.mass << '\t' << one_field(card.title) << '\n';
    return out.str();
}

// This process's own mark in the names of the files it writes beside.
const std::string& own_mark() {
    static const std::string mark = [] {
        std::random_device device;
        char text[16];
        std::snprintf(text, sizeof text, "%08x", static_cast<unsigned>(device()));
        return std::string(text);
    }();
    return mark;
}

} // namespace

bool write_whole_file(const std::filesystem::path& file, const std::string_view bytes) {
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    auto beside = file;
    beside += "." + own_mark() + ".new";
    bool written = false;
    if (std::ofstream out(beside, std::ios::binary | std::ios::trunc); out) {
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        // What it still holds goes to the disk here: a full one shows now.
        out.close();
        written = out.good();
    }
    if (written) {
        std::filesystem::rename(beside, file, error);
        written = !error;
    }
    if (!written) std::filesystem::remove(beside, error);
    return written;
}

void drop_left_beside(const std::filesystem::path& file) {
    const auto name = file.filename().native() + std::filesystem::path(".").native();
    const auto now = std::filesystem::file_time_type::clock::now();
    std::error_code error;
    for (std::filesystem::directory_iterator it(file.parent_path(), error), end; !error && it != end; it.increment(error)) {
        std::error_code problem;
        const auto& path = it->path();
        if (path.extension() != ".new" || !path.filename().native().starts_with(name) || !it->is_regular_file(problem) || problem) continue;
        if (const auto written = it->last_write_time(problem); !problem && now - written > std::chrono::hours(1)) std::filesystem::remove(path, problem);
    }
}

const char* stock_section_name(const StockSection section) noexcept {
    const auto index = static_cast<std::size_t>(section);
    return index < stock_section_count ? section_names[index] : "other";
}

std::optional<StockSection> stock_section_of(const std::string_view name) noexcept {
    for (std::size_t i = 0; i < stock_section_count; ++i)
        if (name == section_names[i]) return static_cast<StockSection>(i);
    return std::nullopt;
}

StockSection stock_section(const formats::WagonDefinition& car) noexcept {
    if (car.engine) {
        switch (car.engine->kind) {
        case formats::EngineKind::electric: return StockSection::electric;
        case formats::EngineKind::diesel: return StockSection::diesel;
        case formats::EngineKind::steam: return StockSection::steam;
        default: return StockSection::other;
        }
    }
    switch (car.kind) {
    case formats::WagonKind::passenger: return StockSection::passenger;
    case formats::WagonKind::freight: return StockSection::freight;
    default: return StockSection::other;
    }
}

StockCard stock_card(const core::Vfs& vfs, const StockItem& item) {
    StockCard card;
    card.item = item;
    card.known = true;
    const auto path = formats::wagon_path(item.folder, item.name, item.engine);
    if (path.empty() || !vfs.exists(path)) return card;
    const auto car = formats::load_wagon(vfs, item.folder, item.name, item.engine);
    if (!car.ok()) return card;
    card.read = true;
    card.section = stock_section(car);
    card.title = readable(car.display_name);
    card.length = car.length;
    card.mass = car.mass;
    return card;
}

struct StockCatalog::Work {
    std::shared_ptr<const core::Vfs> vfs;
    std::vector<StockItem> stock;
    std::filesystem::path cache;
    // The cards known before, by the stock's places, and their files'
    // stamps ("" not known): one whose file is as it was is left alone.
    std::vector<StockCard> held;
    std::vector<std::string> held_stamps;
    std::mutex mutex;
    std::vector<std::tuple<std::size_t, StockCard, std::string>> done; // read since the last poll()
    std::size_t cached = 0;
    std::atomic<bool> stop{false};
    std::thread thread;

    void run() {
        if (!cache.empty()) drop_left_beside(cache);
        const auto before = read_cache(cache);
        std::string text(cache_header);
        text += '\n';
        std::size_t taken = 0;
        for (std::size_t i = 0; i < stock.size(); ++i) {
            if (stop.load(std::memory_order_relaxed)) return;
            const auto& item = stock[i];
            StockCard card;
            std::string stamp;
            bool from_cache = false;
            try {
                stamp = stamp_of(*vfs, formats::wagon_path(item.folder, item.name, item.engine));
                if (i < held_stamps.size() && !stamp.empty() && held_stamps[i] == stamp) {
                    // Known, and its file as it was: its card stays.
                    ++taken;
                    if (!cache.empty()) text += cache_line(held[i], stamp);
                    const std::lock_guard lock(mutex);
                    cached = taken;
                    continue;
                }
                if (const auto it = before.find(key_of(item)); it != before.end() && !stamp.empty() && it->second.stamp == stamp) {
                    card = it->second.card;
                    card.item = item;
                    from_cache = true;
                } else {
                    card = stock_card(*vfs, item);
                }
            } catch (...) {
                card = {};
                card.item = item;
                card.known = true;
            }
            if (from_cache) ++taken;
            if (!cache.empty()) text += cache_line(card, stamp);
            const std::lock_guard lock(mutex);
            done.emplace_back(i, std::move(card), std::move(stamp));
            cached = taken;
        }
        // Kept for the next start, when anything was read anew or went away.
        if (!cache.empty() && (taken != stock.size() || before.size() != stock.size())) (void)write_whole_file(cache, text);
    }
};

StockCatalog::StockCatalog() = default;

StockCatalog::~StockCatalog() {
    stop();
}

void StockCatalog::stop() {
    if (!work_) return;
    work_->stop.store(true);
    if (work_->thread.joinable()) work_->thread.join();
    work_.reset();
}

void StockCatalog::set(std::shared_ptr<const core::Vfs> vfs, std::vector<StockItem> stock, std::filesystem::path cache) {
    stop();
    // The cards known already, by their cars.
    std::unordered_map<std::string, std::size_t> before;
    before.reserve(cards_.size());
    for (std::size_t i = 0; i < cards_.size() && i < stamps_.size(); ++i)
        if (cards_[i].known && !stamps_[i].empty()) before.emplace(key_of(cards_[i].item), i);
    std::vector<StockCard> cards;
    std::vector<std::string> folded, stamps;
    std::unordered_map<std::string, std::size_t> places;
    cards.reserve(stock.size());
    folded.reserve(stock.size());
    stamps.reserve(stock.size());
    places.reserve(stock.size());
    known_ = 0;
    for (const auto& item : stock) {
        StockCard card;
        std::string stamp;
        auto key = key_of(item);
        if (const auto it = before.find(key); it != before.end()) {
            card = cards_[it->second];
            stamp = stamps_[it->second];
            ++known_;
        }
        card.item = item;
        places.emplace(std::move(key), cards.size()); // listed twice: its first card
        folded.push_back(searched(card));
        cards.push_back(std::move(card));
        stamps.push_back(std::move(stamp));
    }
    cards_ = std::move(cards);
    folded_ = std::move(folded);
    stamps_ = std::move(stamps);
    places_ = std::move(places);
    from_cache_ = 0;
    ++revision_;
    if (!vfs || cards_.empty()) {
        // Nothing to read: every card is as known as it will be.
        for (auto& card : cards_) card.known = true;
        known_ = cards_.size();
        return;
    }
    work_ = std::make_unique<Work>();
    work_->vfs = std::move(vfs);
    work_->stock = std::move(stock);
    work_->cache = std::move(cache);
    if (known_ > 0) {
        work_->held = cards_;
        work_->held_stamps = stamps_;
    }
    work_->thread = std::thread([work = work_.get()] { work->run(); });
}

bool StockCatalog::poll() {
    if (!work_) return false;
    std::vector<std::tuple<std::size_t, StockCard, std::string>> done;
    {
        const std::lock_guard lock(work_->mutex);
        done.swap(work_->done);
        from_cache_ = work_->cached;
    }
    if (done.empty()) return false;
    for (auto& [index, card, stamp] : done) {
        if (index >= cards_.size()) continue;
        if (!cards_[index].known) ++known_;
        cards_[index] = std::move(card);
        folded_[index] = searched(cards_[index]);
        stamps_[index] = std::move(stamp);
    }
    ++revision_;
    return true;
}

void StockCatalog::wait() {
    if (work_ && work_->thread.joinable()) work_->thread.join();
    poll();
}

std::array<std::size_t, stock_section_count> StockCatalog::counts() const {
    std::array<std::size_t, stock_section_count> counts{};
    for (const auto& card : cards_)
        if (card.known) ++counts[static_cast<std::size_t>(card.section)];
    return counts;
}

std::vector<std::size_t> StockCatalog::find(const StockFilter& filter, const std::size_t limit) const {
    std::vector<std::size_t> found;
    const auto words = words_of(filter.search);
    for (std::size_t i = 0; i < cards_.size() && found.size() < limit; ++i) {
        const auto& card = cards_[i];
        // A card not read yet is in no section: it shows among all of them.
        if (filter.section && (!card.known || card.section != *filter.section)) continue;
        if (!words.empty() && !std::all_of(words.begin(), words.end(), [&](const std::string& word) { return folded_[i].find(word) != std::string::npos; })) continue;
        found.push_back(i);
    }
    return found;
}

std::optional<std::size_t> StockCatalog::index_of(const StockItem& item) const {
    const auto it = places_.find(key_of(item));
    return it == places_.end() ? std::nullopt : std::optional{it->second};
}

void StockRecent::load(std::filesystem::path file) {
    file_ = std::move(file);
    items_.clear();
    ++revision_;
    if (!file_.empty()) drop_left_beside(file_);
    std::ifstream in(file_, std::ios::binary);
    std::string line;
    while (in && std::getline(in, line) && items_.size() < most) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto fields = fields_of(line);
        if (fields.size() < 3 || (fields[0] != "e" && fields[0] != "w") || fields[2].empty()) continue;
        items_.push_back({.folder = std::string(fields[1]), .name = std::string(fields[2]), .engine = fields[0] == "e"});
    }
}

void StockRecent::add(const StockItem& item) {
    const auto key = key_of(item);
    std::erase_if(items_, [&](const StockItem& other) { return key_of(other) == key; });
    items_.insert(items_.begin(), item);
    if (items_.size() > most) items_.resize(most);
    ++revision_;
    if (file_.empty()) return;
    std::string text;
    for (const auto& kept : items_) text += std::string(kept.engine ? "e" : "w") + '\t' + one_field(kept.folder) + '\t' + one_field(kept.name) + '\n';
    (void)write_whole_file(file_, text);
}

std::vector<StockItem> stock_recent_shown(const std::vector<StockItem>& shown, const std::vector<StockItem>& recent) {
    std::vector<std::string> shown_keys, recent_keys;
    for (const auto& item : shown) shown_keys.push_back(key_of(item));
    for (const auto& item : recent) recent_keys.push_back(key_of(item));
    const auto has = [](const std::vector<std::string>& keys, const std::string& key) { return std::find(keys.begin(), keys.end(), key) != keys.end(); };
    std::vector<StockItem> out;
    for (std::size_t i = 0; i < recent.size(); ++i)
        if (!has(shown_keys, recent_keys[i])) out.push_back(recent[i]);
    for (std::size_t i = 0; i < shown.size(); ++i)
        if (has(recent_keys, shown_keys[i])) out.push_back(shown[i]);
    return out;
}

} // namespace openrts::editor
