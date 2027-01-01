// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/project/move.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_map>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <openrts/assets/model_import.hpp>
#include <openrts/core/json5.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/file_lock.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::project {

namespace fs = std::filesystem;
namespace json5 = core::json5;
using ui::tr;
using ui::trf;

namespace {

std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(text.begin(), text.end());
}

fs::path from_utf8(const std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }

std::vector<std::string> parts_of(const std::string_view path) {
    std::vector<std::string> out;
    for (std::size_t at = 0; at < path.size();) {
        const auto slash = path.find('/', at);
        const auto end = slash == std::string_view::npos ? path.size() : slash;
        if (end > at) out.emplace_back(path.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

std::string folder_of(const std::string_view path) {
    const auto cut = path.find_last_of('/');
    return cut == std::string_view::npos ? std::string() : std::string(path.substr(0, cut));
}

std::string name_of(const std::string_view path) {
    const auto cut = path.find_last_of('/');
    return std::string(cut == std::string_view::npos ? path : path.substr(cut + 1));
}

std::string extension_of(const std::string_view path) {
    const auto name = name_of(path);
    const auto dot = name.find_last_of('.');
    return dot == std::string::npos ? std::string() : name.substr(dot);
}

// What a file is by its name: its extension, openRTS's own texts by both of
// theirs ("x.scene.json5", "lamp.prefab.json5").
std::string kind_of_name(const std::string_view path) {
    static constexpr std::array<std::string_view, 6> own{".prefab.json5", ".scene.json5", ".material.json5", ".terrain.json5", ".trackpiece.json5", ".import.json5"};
    const auto name = core::fold_case(name_of(path));
    for (const auto ending : own)
        if (name.size() > ending.size() && name.ends_with(ending)) return std::string(ending);
    return core::fold_case(extension_of(path));
}

// `to` from the folder `folder`, both from Content ("../Textures/a.png").
std::string relative_to(const std::string_view folder, const std::string_view to) {
    const auto a = parts_of(folder), b = parts_of(to);
    std::size_t same = 0;
    while (same < a.size() && same + 1 < b.size() && core::fold_case(a[same]) == core::fold_case(b[same])) ++same;
    std::string out;
    for (std::size_t i = same; i < a.size(); ++i) out += "../";
    for (std::size_t i = same; i < b.size(); ++i) out += (i > same ? "/" : "") + b[i];
    return out;
}

// The folder beside a file, that names are counted from: Content's alone
// have one.
std::string beside(const Source& file) { return file.root == Root::content ? folder_of(file.path) : std::string(); }

// The folders a name is counted from, in the order the game looks.
std::vector<std::string> bases_of(const LookIn look, const Source& file) {
    const auto folder = beside(file);
    switch (look) {
    case LookIn::content: return {""};
    case LookIn::shapes: return {"SHAPES", ""};
    case LookIn::textures: return {"TEXTURES"};
    case LookIn::terrain_textures: return {"TERRTEX"};
    case LookIn::environments: return {"ENVFILES"};
    case LookIn::environment_textures: return {"ENVFILES/TEXTURES"};
    case LookIn::sounds: return {folder, "SOUND"};
    case LookIn::beside:
    case LookIn::imported_images:
    case LookIn::imported_materials: return {folder};
    case LookIn::shape_images: return {"TEXTURES", folder};
    case LookIn::model_image: return {}; // by its model's (plan_move)
    }
    return {};
}

std::function<void()>& step_hook() {
    static std::function<void()> hook;
    return hook;
}

void step_done() {
    if (step_hook()) step_hook()();
}

// Renames, once more when another program holds the file for a moment (an
// indexer, an antivirus). Never over a file that is there (fs::rename does).
bool rename_file(const fs::path& from, const fs::path& to, std::string& why) {
    std::error_code ec;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (fs::exists(to, ec) && !fs::equivalent(from, to, ec)) {
            why = trf("there is a file of this name: %s", utf8(to).c_str());
            return false;
        }
#ifdef _WIN32
        ec = MoveFileExW(from.c_str(), to.c_str(), 0) ? std::error_code() : std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
        fs::rename(from, to, ec);
#endif
        if (!ec) {
            step_done();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    why = system_text(ec);
    return false;
}

// A file of the move's own (Library/move).
bool write_note(const fs::path& file, const std::string_view bytes) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (write_file_atomically(file, bytes)) {
            step_done();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return false;
}

// A file of the project given `bytes` while it still has `expected`: it is
// read again with the new bytes written beside it already, right before
// they take its place.
enum class Replaced : std::uint8_t { done, changed, failed };
Replaced replace_file(const fs::path& file, const std::string_view expected, const std::string_view bytes) {
    for (int attempt = 0; attempt < 10; ++attempt) {
        bool changed = false;
        const auto still = [&] {
            const auto now = read_whole(file, nullptr, 1);
            changed = now && *now != expected;
            return now && !changed;
        };
        if (write_file_atomically(file, bytes, still)) {
            step_done();
            return Replaced::done;
        }
        if (changed) return Replaced::changed;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return Replaced::failed;
}

// Gone, or never there.
bool remove_file(const fs::path& file) {
    std::error_code ec;
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (fs::remove(file, ec)) step_done();
        if (!fs::exists(file, ec)) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    return false;
}

fs::path journal_folder(const Project& project) { return project.library() / "move"; }

// One program at a time moves a project's files.
class MoveLock {
public:
    explicit MoveLock(const Project& project) : lock_(project.library() / "move.lock") {}
    [[nodiscard]] bool held() const { return lock_.held(); }
    // Why it is not, translated.
    [[nodiscard]] std::string why() const {
        return lock_.busy() ? std::string(tr("another editor is moving files of this project now: try again when it ends")) : trf("%s cannot be written", utf8(lock_.file()).c_str());
    }

private:
    FileLock lock_;
};

// Whether the files' places on the disk are where their names say. A folder
// on the way, or a file, that is a link leads out of the project, and
// inside it to a place the references do not name. Each folder is looked at
// once.
class Places {
public:
    explicit Places(const Project& project) : project_(project) {}
    // "" they are; or why not, translated.
    [[nodiscard]] std::string why_not(const Source& file) {
        if (auto why = folder({file.root, folder_of(file.path)}); !why.empty()) return why;
        return is_link(source_file(project_, file)) ? link(file) : std::string();
    }

private:
    [[nodiscard]] static std::string link(const Source& place) {
        return trf("%s is a link to another place: files are not moved through it", shown_name(place).c_str());
    }
    [[nodiscard]] std::string folder(const Source& place) {
        if (place.path.empty()) return {};
        const Source key{place.root, core::fold_case(place.path)};
        const auto [it, fresh] = known_.try_emplace(key);
        if (!fresh) return it->second;
        auto why = folder({place.root, folder_of(place.path)});
        const auto at = source_file(project_, place);
        if (why.empty() && is_link(at)) why = link(place);
        // And by the disk's own word, where it gives one.
        std::error_code ec;
        if (why.empty() && fs::exists(at, ec)) {
            const auto real = fs::canonical(at, ec);
            const auto root = ec ? fs::path() : fs::canonical(source_file(project_, {place.root, {}}), ec);
            if (!ec && std::mismatch(root.begin(), root.end(), real.begin(), real.end()).first != root.end()) why = link(place);
        }
        known_[key] = why;
        return why;
    }

    const Project& project_;
    std::map<Source, std::string> known_;
};

// A field without the number in it: layers[2] is one of the layers[].
std::string field_kind(const std::string& what) {
    std::string out;
    bool inside = false;
    for (const char c : what) {
        if (c == ']') inside = false;
        if (!inside) out += c;
        if (c == '[') inside = true;
    }
    return out;
}

} // namespace

// ---- Names ----------------------------------------------------------------

NameChange::NameChange(ContentFiles before, std::vector<FileMove> moves) : before_(std::move(before)), after_(before_) {
    for (const auto& m : moves) after_.remove(m.from);
    for (const auto& m : moves) {
        after_.add(m.to);
        moves_[core::fold_case(m.from)] = m.to;
    }
}

std::string NameChange::moved(const std::string& file) const {
    const auto it = moves_.find(core::fold_case(file));
    return it == moves_.end() ? file : it->second;
}

Source NameChange::moved(Source file) const {
    if (file.root == Root::content) file.path = moved(file.path);
    return file;
}

std::optional<std::string> NameChange::name_for(const Source& file, const LookIn look, const std::string& text, const Found& target) const {
    if (target.where != Found::Where::content) return std::nullopt; // the game's file: no other name for it
    // From the folder the name was counted from first.
    std::vector<std::string> bases = bases_of(look, file);
    const auto old = before_.find(file, look, text);
    if (old.where == Found::Where::content)
        for (std::size_t i = 0; i < bases.size(); ++i) {
            const auto base = core::VirtualPath::parse(bases[i]);
            const auto at = base ? base->resolve(text) : std::nullopt;
            if (at && at->key() == core::fold_case(old.path)) {
                std::rotate(bases.begin(), bases.begin() + static_cast<std::ptrdiff_t>(i), bases.begin() + static_cast<std::ptrdiff_t>(i) + 1);
                break;
            }
        }
    std::vector<std::string> names;
    for (const bool up : {false, true}) // "../" only when nothing else leads there
        for (const auto& base : bases) {
            auto name = relative_to(base, target.path);
            if (name.starts_with("../") == up) names.push_back(std::move(name));
        }
    const bool backward = text.find('\\') != std::string::npos && text.find('/') == std::string::npos;
    for (auto& name : names) {
        if (after_.find(file, look, name) != target) continue;
        if (backward) std::replace(name.begin(), name.end(), '/', '\\');
        return name;
    }
    return std::nullopt;
}

std::optional<std::string> NameChange::operator()(const Source& file, const LookIn look, const std::string& text) const {
    const auto old = before_.find(file, look, text);
    if (old.where != Found::Where::content) return std::nullopt;
    const auto new_file = moved(file);
    const Found wanted{Found::Where::content, moved(old.path)};
    if (after_.find(new_file, look, text) == wanted) return std::nullopt;
    return name_for(new_file, look, text, wanted);
}

std::vector<NamePlace> name_places(const std::vector<Reference>& references, const std::vector<std::optional<std::string>>& texts) {
    std::set<std::string> given;
    for (const auto& t : texts)
        if (t) given.insert(*t);
    std::vector<NamePlace> out;
    for (std::size_t i = 0; i < references.size() && i < texts.size(); ++i) {
        const auto& r = references[i];
        if (texts[i] || (given.contains(r.text) && r.what != kept_block_name))
            out.push_back({.object = r.object, .what = r.what, .nth = r.nth, .look = r.look, .was = r.text, .now = texts[i] ? *texts[i] : r.text});
    }
    return out;
}

NamesBack names_back(const std::vector<Reference>& references, const std::vector<NamePlace>& places) {
    NamesBack out;
    out.texts.resize(references.size());
    std::map<std::tuple<std::uint64_t, std::string, std::uint32_t>, std::size_t> at;
    std::map<std::uint64_t, std::vector<std::size_t>> of_object;
    for (std::size_t i = 0; i < references.size(); ++i) {
        const auto& r = references[i];
        if (r.what == kept_block_name) continue;
        at.emplace(std::tuple{r.object, r.what, r.nth}, i);
        of_object[r.object].push_back(i);
    }
    // The places of one list with one name, the move's and those that had it.
    std::map<std::tuple<std::uint64_t, std::string, std::string>, std::vector<const NamePlace*>> lists;
    for (const auto& p : places) lists[{p.object, field_kind(p.what), p.now}].push_back(&p);
    for (const auto& [key, list] : lists) {
        const auto moved = std::find_if(list.begin(), list.end(), [](const NamePlace* p) { return p->was != p->now; });
        if (moved == list.end()) continue;
        std::vector<std::size_t> now;
        for (const auto* p : list)
            if (const auto it = at.find({p->object, p->what, p->nth}); it != at.end() && references[it->second].text == p->now) now.push_back(it->second);
        if (now.size() == list.size()) { // each where the move left it
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (list[i]->was == list[i]->now) continue;
                out.texts[now[i]] = list[i]->was;
                ++out.count;
            }
            continue;
        }
        // Not so (a layer put before them, one taken away): the places say
        // nothing any more. The name does, when it is the move's alone and
        // had one name before.
        const auto object = of_object.find(std::get<0>(key));
        if (object == of_object.end()) continue;
        now.clear();
        for (const auto i : object->second)
            if (references[i].text == std::get<2>(key) && field_kind(references[i].what) == std::get<1>(key)) now.push_back(i);
        const auto& was = (*moved)->was;
        if (now.size() <= list.size() && std::all_of(list.begin(), list.end(), [&](const NamePlace* p) { return p->was == was; })) {
            for (const auto i : now) out.texts[i] = was;
            out.count += now.size();
        } else {
            out.left.insert(out.left.end(), now.begin(), now.end());
        }
    }
    return out;
}

// ---- The plan -------------------------------------------------------------

std::string why_not_name(const std::string_view path) {
    const auto parts = parts_of(path);
    if (parts.empty() || path.front() == '/' || path.back() == '/' || path.find("//") != std::string_view::npos) return tr("a name is needed");
    for (const auto& part : parts) {
        if (part == "." || part == "..") return tr("the new place must be inside the project's Content folder");
        for (const char c : part)
            if (static_cast<unsigned char>(c) < 0x20 || std::string_view("<>:\"|?*\\").find(c) != std::string_view::npos)
                return trf("a file's name cannot have this in it: %s", (static_cast<unsigned char>(c) < 0x20 ? std::string("(...)") : std::string(1, c)).c_str());
        if (part.back() == '.' || part.back() == ' ' || part.front() == ' ') return tr("a name cannot begin with a blank or end with a blank or a dot");
        if (part.find(".tmp-") != std::string::npos) return tr("a name with .tmp- in it is a temporary file's");
        // con.s as con; com1..com9 and lpt1..lpt9, the raised 1, 2, 3 too, and no more (con1.s is a name like any other).
        auto stem = core::fold_case(part.substr(0, part.find('.')));
        while (!stem.empty() && stem.back() == ' ') stem.pop_back();
        static constexpr std::array<std::string_view, 6> reserved{"con", "prn", "aux", "nul", "conin$", "conout$"};
        static constexpr std::array<std::string_view, 12> ports{"1", "2", "3", "4", "5", "6", "7", "8", "9", "\xC2\xB9", "\xC2\xB2", "\xC2\xB3"};
        const bool port = (stem.starts_with("com") || stem.starts_with("lpt")) && std::find(ports.begin(), ports.end(), std::string_view(stem).substr(3)) != ports.end();
        if (port || std::find(reserved.begin(), reserved.end(), stem) != reserved.end()) return trf("Windows keeps this name for itself: %s", part.c_str());
    }
    const auto first = core::fold_case(parts.front());
    if (first == "scenes" || first == "terrain" || first == "scatter")
        return tr("Content/Scenes, Content/Terrain and Content/Scatter are the built scenes', ground's and planting's names: choose another folder");
    return {};
}

MovePlan plan_move(const Project& project, std::vector<FileMove> moves, const MoveOptions& options) {
    MovePlan plan;
    plan.files_there = options.files_there;
    const auto given = moves;
    ScanOptions scan;
    scan.in_game = options.in_game;
    const auto all = References::scan(project, scan, options.known);
    if (!all) {
        plan.error = tr("the project's files could not be read");
        return plan;
    }
    // Files nobody has seen would stay behind, or lose what they name.
    if (!all->unread().empty()) {
        const auto& u = all->unread().front();
        plan.error = trf("%s could not be read whole (%s): what is in it is not known, so nothing is moved", u.path.c_str(), u.why.c_str());
        return plan;
    }
    for (const auto* f : all->files())
        if (f->closed) {
            plan.error = trf("%s cannot be read", shown_name(f->file).c_str());
            return plan;
        }
    // The files before and after: with files moved by hand the disk has the
    // new ones already, the old names are put back to know what led there.
    ContentFiles before = all->content();
    for (auto& m : moves) {
        for (auto* text : {&m.from, &m.to}) std::replace(text->begin(), text->end(), '\\', '/');
        // One moved by hand has its name on the disk already.
        if (auto why = options.files_there ? std::string() : why_not_name(m.to); !why.empty()) {
            plan.error = m.to + ": " + why;
            return plan;
        }
    }
    if (options.files_there) {
        for (const auto& m : moves) {
            if (!before.has(m.to)) plan.error = trf("no such file: %s", m.to.c_str());
            else if (before.has(m.from)) plan.error = trf("there is a file of this name: %s", m.from.c_str());
            if (!plan.error.empty()) return plan;
        }
        // Several old names may lead to one file (copies made one).
        for (const auto& m : moves) before.remove(m.to);
        for (const auto& m : moves) before.add(m.from);
        plan.files = std::move(moves);
        plan.asked = plan.files.size();
    } else {
        std::set<std::string> going, taken;
        const auto add = [&](const std::string& from, const std::string& to) {
            if (!going.insert(core::fold_case(from)).second) return false;
            plan.files.push_back({from, to});
            return true;
        };
        for (const auto& m : moves) {
            if (const auto there = before.spelled(m.from)) {
                if (kind_of_name(m.to) != kind_of_name(*there)) {
                    plan.error = trf("the extension stays %s: another one is another kind of file", kind_of_name(*there).c_str());
                    return plan;
                }
                add(*there, m.to);
                continue;
            }
            // A folder: every file in it.
            const auto prefix = core::fold_case(m.from) + "/";
            const auto count = plan.files.size();
            if (core::fold_case(m.to).starts_with(prefix)) {
                plan.error = tr("a folder cannot go into itself");
                return plan;
            }
            const auto deep = parts_of(m.from).size();
            const auto inside = [&](const std::string& name) { // its path from that folder, as the disk spells it
                std::size_t at = 0;
                for (std::size_t i = 0; i < deep; ++i) at = name.find('/', at) + 1;
                return name.substr(at);
            };
            for (const auto& [key, name] : before.all())
                if (key.starts_with(prefix)) add(name, m.to + "/" + inside(name));
            if (plan.files.size() == count) {
                plan.error = Places(project).why_not({Root::content, m.from}); // a link itself: not gone into
                if (plan.error.empty()) plan.error = trf("no such file: %s", m.from.c_str());
                return plan;
            }
            // A folder in it that is a link would stay, with all behind it.
            for (const auto& link : all->links())
                if (link.root == Root::content && core::fold_case(link.path).starts_with(prefix)) {
                    plan.error = Places(project).why_not(link);
                    return plan;
                }
        }
        std::erase_if(plan.files, [](const FileMove& m) { return m.from == m.to; });
        plan.asked = plan.files.size();
        // What belongs to them by its name, and to that (a season's variant
        // has a material and import settings of its own).
        const auto take_belongings = [&](const auto& self, const std::string& from, const std::string& to) -> void {
            const auto old_stem = from.substr(0, from.size() - extension_of(from).size()), new_stem = to.substr(0, to.size() - extension_of(to).size());
            for (const auto& name : before.belongings(from)) {
                std::string there;
                if (folder_of(name).size() != folder_of(from).size()) {
                    // A season's variant: the same folder beside the new place.
                    const auto variant = name_of(folder_of(name));
                    const auto folder = folder_of(to);
                    there = (folder.empty() ? "" : folder + "/") + variant + "/" + name_of(to);
                } else if (core::fold_case(name).starts_with(core::fold_case(from))) {
                    there = to + name.substr(from.size());
                } else {
                    there = new_stem + name.substr(old_stem.size());
                }
                // Another file's too (a.ace and a.png share a.material.json5): it stays.
                const auto owners = before.owners(name);
                const bool shared = std::any_of(owners.begin(), owners.end(), [&](const std::string& o) { return !going.contains(core::fold_case(o)); });
                if (shared) plan.warnings.push_back(trf("%s stays: another file has it too", name.c_str()));
                else if (add(name, there)) self(self, name, there);
            }
        };
        for (std::size_t i = 0; i < plan.asked; ++i) {
            const auto [from, to] = plan.files[i];
            take_belongings(take_belongings, from, to);
            const auto folder = folder_of(to).empty() ? std::string() : folder_of(to) + "/";
            // What it names and no file that stays does.
            const auto its_own = [&](const std::string& file) {
                const auto users = all->used_by(file);
                return std::none_of(users.begin(), users.end(), [&](const References::Use& u) { return u.file->file.root != Root::content || !going.contains(core::fold_case(u.file->file.path)); });
            };
            // A glTF's own buffers and an OBJ's own .mtl beside it go with it into another folder.
            for (const auto& need : all->needs({Root::content, from})) {
                if (folder_of(from) == folder_of(to) || need.found->where != Found::Where::content) continue;
                if (need.reference->what.rfind("buffers", 0) != 0 && need.reference->look != LookIn::imported_materials) continue;
                const auto& part = need.found->path;
                if (folder_of(part) == folder_of(from) && its_own(part)) add(part, folder + name_of(part));
            }
            // An FBX keeps the names it has: its own images that it would not
            // find from the new place go with it, as they lie about it.
            if (assets::model_file(from) != assets::ModelFile::fbx) continue;
            for (const auto& need : all->needs({Root::content, from})) {
                if (need.found->where != Found::Where::content || before.find({Root::content, to}, need.reference->look, need.reference->text) == *need.found) continue;
                const auto& image = need.found->path;
                if (!its_own(image)) continue;
                const auto old_folder = folder_of(from).empty() ? std::string() : core::fold_case(folder_of(from)) + "/";
                auto place = core::fold_case(image).starts_with(old_folder) ? image.substr(old_folder.size()) : "textures/" + name_of(image);
                // A folder called after it ("wagon.fbm") is called after it again.
                const auto stem_of = [](const std::string& file) { return name_of(file.substr(0, file.size() - extension_of(file).size())); };
                for (const char* tail : {".fbm/", "/"})
                    if (const auto of = stem_of(from) + tail; core::fold_case(place).starts_with(core::fold_case(of))) {
                        place = stem_of(to) + tail + place.substr(of.size());
                        break;
                    }
                add(image, folder + place);
            }
        }
        // A folder of the new name in another case: it keeps its spelling
        // while files of it stay; one all of whose files go is called anew.
        struct Folder {
            std::string spelled;
            bool stays = false;
        };
        std::map<std::string, Folder> folders;
        for (const auto& [key, name] : before.all())
            for (auto cut = name.find('/'); cut != std::string::npos; cut = name.find('/', cut + 1)) {
                auto& f = folders[core::fold_case(name.substr(0, cut))];
                if (f.spelled.empty()) f.spelled = name.substr(0, cut);
                f.stays = f.stays || !going.contains(key);
            }
        for (auto& m : plan.files) {
            const auto parts = parts_of(m.to);
            std::string folder;
            for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
                auto& f = folders[core::fold_case((folder.empty() ? "" : folder + "/") + parts[i])];
                if (!f.stays) f = {.spelled = (folder.empty() ? "" : folder + "/") + parts[i], .stays = true};
                folder = f.spelled;
            }
            m.to = (folder.empty() ? "" : folder + "/") + parts.back();
        }
        plan.asked = static_cast<std::size_t>(std::count_if(plan.files.begin(), plan.files.begin() + static_cast<std::ptrdiff_t>(plan.asked),
                                                            [](const FileMove& m) { return m.from != m.to; }));
        std::erase_if(plan.files, [](const FileMove& m) { return m.from == m.to; });
        if (plan.files.empty()) {
            plan.error = tr("it is there already");
            return plan;
        }
        for (const auto& m : plan.files) {
            const auto key = core::fold_case(m.to);
            if (!taken.insert(key).second || (before.has(m.to) && !going.contains(key))) {
                plan.error = trf("there is a file of this name: %s", m.to.c_str());
                return plan;
            }
            // A file where a folder of the new name is wanted.
            for (auto folder = folder_of(m.to); !folder.empty(); folder = folder_of(folder))
                if (before.has(folder) && !going.contains(core::fold_case(folder))) {
                    plan.error = trf("there is a file of this name: %s", folder.c_str());
                    return plan;
                }
        }
    }
    Places places(project);
    if (!plan.files_there)
        for (const auto& m : plan.files)
            for (const auto* name : {&m.from, &m.to})
                if (auto why = places.why_not({Root::content, *name}); !why.empty()) {
                    plan.error = std::move(why);
                    return plan;
                }
    plan.names = NameChange(before, plan.files);
    const auto& names = plan.names;
    // Joined by the names alone from now on: what lies at the new place, and
    // what goes there beside another's file.
    if (!plan.files_there)
        for (const auto& m : plan.files) {
            const auto stays = [&](const std::string& name) { return before.has(name) && names.moved(name) == name; };
            const auto was = before.owners(m.from);
            for (const auto& name : before.belongings(m.to))
                if (stays(name) && core::fold_case(m.from) != core::fold_case(m.to)) plan.warnings.push_back(trf("%s will belong to %s by its name", name.c_str(), m.to.c_str()));
            for (const auto& owner : names.after().owners(m.to))
                if (stays(owner) && std::find(was.begin(), was.end(), owner) == was.end())
                    plan.warnings.push_back(trf("%s will belong to %s by its name", m.to.c_str(), owner.c_str()));
        }

    // Every reference as it leads before and after; the same name of the
    // same place decided once.
    struct Decision {
        enum class Do : std::uint8_t { nothing, rewrite, leave, shadowed } what = Do::nothing;
        std::string text;
        std::string now, after;
    };
    std::unordered_map<std::string, Decision> known;
    struct Shadowed {
        std::string game, project;
        std::vector<std::string> files; // whose references
    };
    std::map<std::string, Shadowed> shadowed; // by the game's file, folded
    // A moved file is read under its new name when it went by hand.
    std::map<std::string, std::string> back;
    if (options.files_there)
        for (const auto& m : plan.files) back[core::fold_case(m.to)] = m.from;
    struct Place {
        Source before, after; // the file's names
        bool by_hand = false;
        std::string key;      // of what its names are counted from
        std::string names;    // a model's file: of its own names, both of them (as_imported)
    };
    const auto place_of = [&](const Source& file) {
        const auto was = file.root == Root::content ? back.find(core::fold_case(file.path)) : back.end();
        Place p{.by_hand = was != back.end()};
        p.before = p.by_hand ? Source{Root::content, was->second} : file;
        p.after = names.moved(p.before);
        p.key = std::to_string(static_cast<int>(p.before.root)) + (p.by_hand ? "h|" : "|") + core::fold_case(beside(p.before)) + "|" + core::fold_case(beside(p.after)) + "|";
        if (assets::model_file(p.before.path) != assets::ModelFile::none || core::fold_case(extension_of(p.before.path)) == ".mtl")
            p.names = core::fold_case(p.before.path) + "|" + core::fold_case(p.after.path) + "|";
        return p;
    };
    const auto decide = [&](const Place& at, const Reference& r) -> const Decision& {
        auto [it, fresh] = known.try_emplace(at.key + (as_imported(r.look) ? at.names : std::string()) + std::to_string(static_cast<int>(r.look)) + "|" + r.text);
        auto& d = it->second;
        if (!fresh) return d;
        const auto led = names.before().find(at.before, r.look, r.text);
        if (led.where == Found::Where::missing) return d;
        Found wanted = led;
        if (led.where == Found::Where::content) wanted.path = names.moved(led.path);
        const auto leads = names.after().find(at.after, r.look, r.text);
        // A path another program can follow stays one, though openRTS would
        // find the image by its name (an FBX's names are never written).
        const bool followed = core::fold_case(extension_of(at.before.path)) == ".fbx" || !names.before().as_written(at.before, r.look, r.text, led)
            || names.after().as_written(at.after, r.look, r.text, leads);
        // A file moved by hand: its own names that lead somewhere from its
        // new place were seen to (or suit it).
        if ((leads == wanted && followed) || (at.by_hand && leads.where != Found::Where::missing)) return d;
        d.now = led.path;
        d.after = leads.where == Found::Where::missing ? std::string() : leads.path;
        if (led.where == Found::Where::game) {
            d.what = Decision::Do::shadowed;
        } else if (auto name = names.name_for(at.after, r.look, r.text, wanted)) {
            d.what = Decision::Do::rewrite;
            d.text = std::move(*name);
        } else {
            d.what = Decision::Do::leave;
        }
        return d;
    };
    // A material's match goes by the image's name in its model: it changes
    // with that one and only so (a .s is not rewritten).
    const auto decide_match = [&](const FileReferences& material, const Reference& r) {
        Decision d;
        const auto of = model_of_material(material.file);
        std::set<std::string> after;
        for (const auto* model : of ? all->image_lists(*of) : std::vector<const FileReferences*>()) {
            if (!model->own) continue;
            const auto at = place_of(model->file);
            for (const auto* image : images_matched(*model, r.text)) {
                const auto& now = decide(at, *image);
                const auto& name = now.what == Decision::Do::rewrite ? now.text : image->text;
                after.insert(name.substr(name.find_last_of("/\\") + 1));
                if (now.what == Decision::Do::rewrite) d.now = now.now, d.after = names.moved(now.now);
            }
        }
        const auto folder = r.text.substr(0, r.text.find_last_of("/\\") + 1);
        if (d.now.empty() || (after.size() == 1 && core::fold_case(folder + *after.begin()) == core::fold_case(r.text))) return d;
        // Two images of this name that are called differently now: it has room for one.
        d.what = after.size() == 1 ? Decision::Do::rewrite : Decision::Do::leave;
        if (after.size() == 1) d.text = folder + *after.begin();
        else d.after.clear();
        return d;
    };
    for (const auto* read : all->files()) {
        const auto place = place_of(read->file);
        if (!read->error.empty()) {
            plan.unread.push_back(shown_name(read->file) + ": " + read->error);
            if (read->references.empty()) continue;
        }
        std::vector<std::optional<std::string>> texts;
        std::size_t rewritten = 0;
        for (std::size_t i = 0; i < read->references.size(); ++i) {
            const auto& r = read->references[i];
            const auto matched = r.look == LookIn::model_image ? decide_match(*read, r) : Decision{};
            const auto& d = r.look == LookIn::model_image ? matched : decide(place, r);
            if (d.what == Decision::Do::nothing) continue;
            if (d.what == Decision::Do::shadowed) {
                auto& s = shadowed.try_emplace(core::fold_case(d.now), Shadowed{.game = d.now, .project = d.after}).first->second;
                if (s.files.empty() || s.files.back() != shown_name(place.before)) s.files.push_back(shown_name(place.before));
                continue;
            }
            if (d.what == Decision::Do::rewrite && read->own && r.written != Written::binary) {
                if (texts.empty()) texts.resize(read->references.size());
                texts[i] = d.text;
                ++rewritten;
                continue;
            }
            plan.left.push_back({.file = place.before, .text = r.text, .line = r.line, .object = r.object, .leads_now = d.now, .leads_after = d.after});
        }
        if (rewritten == 0) continue;
        FileChange change{.file = place.after, .references = rewritten};
        const auto bytes = read_whole(source_file(project, read->file));
        std::string why;
        std::optional<std::string> after;
        if (!bytes) {
            why = tr("it cannot be read");
        } else {
            // Written since it was read: the names are not of these places. Once
            // more with every file read, for one changed with its size and time as
            // they were (a drive of coarse times).
            const auto there = read_references(read->file, *bytes);
            if (!std::equal(there.references.begin(), there.references.end(), read->references.begin(), read->references.end(), [](const Reference& a, const Reference& b) { return a.text == b.text; })) {
                if (options.known) {
                    auto anew = options;
                    anew.known = nullptr;
                    return plan_move(project, given, anew);
                }
                plan.error = trf("%s changed meanwhile: look at the changes again", shown_name(read->file).c_str());
                return plan;
            }
            after = rewrite_references(read->file, *bytes, texts, why, &there);
        }
        if (!after) {
            plan.error = trf("the references in %s cannot be rewritten: %s", shown_name(read->file).c_str(), why.c_str());
            return plan;
        }
        if (why = places.why_not(read->file); !why.empty()) {
            plan.error = std::move(why);
            return plan;
        }
        change.places = name_places(read->references, texts);
        change.before = *bytes;
        change.after = std::move(*after);
        for (std::size_t i = 0; i < texts.size(); ++i)
            if (texts[i])
                if (const std::pair name{read->references[i].text, *texts[i]}; std::find(change.names.begin(), change.names.end(), name) == change.names.end() && change.names.size() < 100)
                    change.names.push_back(name);
        plan.changes.push_back(std::move(change));
    }
    for (const auto& [_, s] : shadowed) {
        const auto more = s.files.size() > 1 ? " " + trf("and %zu more", s.files.size() - 1) : std::string();
        plan.warnings.push_back(trf("%s will show the project's %s instead of the game's %s", (s.files.front() + more).c_str(), s.project.c_str(), s.game.c_str()));
    }
    for (const auto& link : all->links()) {
        std::error_code ec;
        if (fs::is_directory(source_file(project, link), ec)) plan.unread.push_back(trf("%s: a link to another place, not gone into", shown_name(link).c_str()));
    }
    // Files the game finds by their name and place, no reference to them.
    static constexpr std::array<std::string_view, 12> by_place{".trk", ".tdb", ".rdb", ".tit", ".rit", ".w", ".ws", ".t", ".raw", ".td", ".dat", ".haz"};
    for (std::size_t i = 0; i < plan.asked; ++i)
        if (const auto extension = core::fold_case(extension_of(plan.files[i].from)); std::find(by_place.begin(), by_place.end(), extension) != by_place.end())
            plan.warnings.push_back(trf("the game finds %s by its name and place: in another it may not", plan.files[i].from.c_str()));
    for (std::size_t i = 0; i < plan.asked; ++i)
        for (const auto& owner : names.before().owners(plan.files[i].from)) {
            if (names.moved(owner) != owner) continue;
            // One that names it as well (an OBJ its .mtl) is led to it.
            const auto needs = all->needs({Root::content, owner});
            if (std::any_of(needs.begin(), needs.end(), [&](const References::Use& u) {
                    return names.before().find({Root::content, owner}, u.reference->look, u.reference->text) == Found{Found::Where::content, plan.files[i].from};
                }))
                continue;
            plan.warnings.push_back(trf("%s belongs to %s by its name: apart they are not joined", plan.files[i].from.c_str(), owner.c_str()));
        }
    return plan;
}

// ---- Doing it ---------------------------------------------------------------

namespace {

// Library/move: what a move under way does, for a program killed midway:
// journal.json5 and `texts`, the changed files' bytes before and after one
// after another (one file: a thousand of them take seconds). Beside it:
// `done`, the move is over (another program may hold the journal, and one
// alone is a move to put back); `placing`, of files that take each other's
// names: all are aside, they are being given the new ones.
bool move_under_way(const Project& project) {
    std::error_code ec;
    return fs::exists(journal_folder(project) / "journal.json5", ec) && !fs::exists(journal_folder(project) / "done", ec);
}

void drop_journal(const Project& project) {
    const auto folder = journal_folder(project);
    std::error_code ec;
    if (!fs::exists(folder, ec)) return;
    write_note(folder / "done", "");
    // The journal first: without it the rest means nothing.
    if (remove_file(folder / "journal.json5")) fs::remove_all(folder, ec);
}

// A journal's name that leads into its folder of the project and nowhere
// else (not why_not_name: a file there may be called as no new one should).
bool inside_project(const Source& file) {
    const auto parts = parts_of(file.path);
    if (file.root == Root::project && file.path != project_file_name) return false;
    return !parts.empty() && file.path.front() != '/' && file.path.find(':') == std::string::npos && std::find(parts.begin(), parts.end(), "..") == parts.end();
}

// Files that take each other's names (a and b exchanged).
bool crossed_names(const std::vector<FileMove>& files) {
    std::map<std::string, std::size_t> from;
    for (std::size_t i = 0; i < files.size(); ++i) from[core::fold_case(files[i].from)] = i;
    for (std::size_t i = 0; i < files.size(); ++i)
        if (const auto it = from.find(core::fold_case(files[i].to)); it != from.end() && it->second != i) return true;
    return false;
}

// Where the file `i` of a move waits for its new name.
fs::path aside_of(const fs::path& from, const std::size_t i) {
    auto aside = from;
    aside += ".tmp-move-" + std::to_string(i);
    return aside;
}

// A file to rewrite, at its name on the disk before the move.
struct Rewrite {
    Source file;
    const FileChange* change = nullptr;
};

constexpr std::array<std::pair<Root, std::string_view>, 6> root_names{{{Root::content, "content"},
                                                                       {Root::scenes, "scenes"},
                                                                       {Root::terrain, "terrain"},
                                                                       {Root::scatter, "scatter"},
                                                                       {Root::trains, "trains"},
                                                                       {Root::project, "project"}}};

bool write_journal(const Project& project, const MovePlan& plan, const std::vector<Rewrite>& rewrites) {
    const auto folder = journal_folder(project);
    std::error_code ec;
    fs::remove_all(folder, ec);
    if (fs::exists(folder / "journal.json5", ec) || fs::exists(folder / "done", ec) || fs::exists(folder / "placing", ec)) return false;
    fs::create_directories(folder, ec);
    std::ostringstream out;
    out << "// openRTS: a move of files under way; put back when the project is opened.\n// files: of Content; changes: of the folder `root`.\n"
           "// before, after: where in \"texts\" the file's bytes are, and how many.\n{\n  format: \"openrts-move/3\",\n  files: [\n";
    if (!plan.files_there)
        for (const auto& m : plan.files) out << "    { from: " << json5::quote(m.from) << ", to: " << json5::quote(m.to) << " },\n";
    out << "  ],\n  changes: [\n";
    // The one of the move before may still be looked into (an antivirus).
    std::ofstream texts(folder / "texts", std::ios::binary);
    for (int attempt = 1; attempt < 10 && !texts.is_open(); ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        texts.open(folder / "texts", std::ios::binary);
    }
    std::size_t at = 0;
    const auto put = [&](const std::string& bytes) {
        texts.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        const auto place = "[" + std::to_string(at) + ", " + std::to_string(bytes.size()) + "]";
        at += bytes.size();
        return place;
    };
    for (const auto& r : rewrites) {
        const auto root = std::find_if(root_names.begin(), root_names.end(), [&](const auto& n) { return n.first == r.file.root; });
        out << "    { root: \"" << root->second << "\", file: " << json5::quote(r.file.path) << ", before: " << put(r.change->before);
        out << ", after: " << put(r.change->after) << " },\n";
    }
    out << "  ],\n}\n";
    texts.close();
    if (texts.fail()) return false;
    // Last: a journal there has all it names.
    return write_file_atomically(folder / "journal.json5", out.str());
}

// The folders of `file` not there yet, the topmost last.
std::vector<fs::path> missing_folders(const fs::path& file) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (auto folder = file.parent_path(); !folder.empty() && !fs::exists(folder, ec); folder = folder.parent_path()) out.push_back(folder);
    return out;
}

// The folders of these files of Content spelled as here: a file moved into a
// folder called the same in another case left it as it was.
bool spell_folders(const Project& project, const std::vector<std::string>& files, std::string& why) {
#ifdef _WIN32
    std::set<std::string> seen;
    for (const auto& file : files) {
        std::string path;
        for (const auto& part : parts_of(folder_of(file))) {
            const auto parent = source_file(project, {Root::content, path});
            path += (path.empty() ? "" : "/") + part;
            if (!seen.insert(path).second) continue;
            WIN32_FIND_DATAW found;
            const auto handle = FindFirstFileW((parent / from_utf8(part)).c_str(), &found);
            if (handle == INVALID_HANDLE_VALUE) continue;
            FindClose(handle);
            if (fs::path(found.cFileName) == from_utf8(part)) continue;
            if (!rename_file(parent / found.cFileName, parent / from_utf8(part), why)) {
                why = trf("%s cannot be renamed: %s", path.c_str(), why.c_str());
                return false;
            }
        }
    }
#else // two folders, not one
    (void)project, (void)files, (void)why;
#endif
    return true;
}

std::vector<std::string> names_of(const std::vector<FileMove>& files, std::string FileMove::* which) {
    std::vector<std::string> out;
    for (const auto& m : files) out.push_back(m.*which);
    return out;
}

std::string listed(const std::vector<std::string>& names) {
    std::string list;
    for (const auto& n : names) list += (list.empty() ? "" : ", ") + n;
    return list;
}

// recover_move with the lock held.
std::string recover_held(const Project& project) {
    const auto folder = journal_folder(project);
    if (!move_under_way(project)) {
        drop_journal(project); // killed before the move began, or after it ended
        return {};
    }
    const auto unread = [&] { return trf("%s does not read: a move of files may be half done", utf8(folder / "journal.json5").c_str()); };
    const auto text = read_whole(folder / "journal.json5");
    const auto parsed = json5::parse(text.value_or(""));
    if (!text || !parsed.ok() || !parsed.value->is_object()) return unread();
    std::error_code ec;
    std::vector<std::string> trouble, since;
    const auto text_of = [](const json5::Value& v, const char* name) {
        const auto* x = v.is_object() ? v.find(name) : nullptr;
        return x && x->is_string() ? x->string : std::string();
    };
    const auto format = text_of(*parsed.value, "format");
    // The first format had no root: the project's folders by their names, for
    // the files that went too; it and the second had two files of texts for
    // each change, by its number.
    const bool first = format == "openrts-move/1", apart = first || format == "openrts-move/2";
    if (!apart && format != "openrts-move/3") return unread();
    const auto place = [&](std::string name) { return first ? source_named(name) : Source{Root::content, std::move(name)}; };
    std::vector<FileMove> files;
    if (const auto* list = parsed.value->find("files"); list && list->is_array())
        for (const auto& item : list->items) files.push_back({text_of(item, "from"), text_of(item, "to")});
    struct Change {
        Source file;
        std::string number;
        std::pair<std::size_t, std::size_t> before, after;
    };
    std::vector<Change> changes;
    const auto place_in = [](const json5::Value& item, const char* name) {
        const auto* v = item.is_object() ? item.find(name) : nullptr;
        if (!v || !v->is_array() || v->items.size() != 2 || !v->items[0].is_number() || !v->items[1].is_number() || v->items[0].number < 0.0 || v->items[1].number < 0.0)
            return std::pair{std::string::npos, std::size_t{0}};
        return std::pair{static_cast<std::size_t>(v->items[0].number), static_cast<std::size_t>(v->items[1].number)};
    };
    if (const auto* list = parsed.value->find("changes"); list && list->is_array())
        for (const auto& item : list->items) {
            Change change{place(text_of(item, "file")), text_of(item, "bytes"), place_in(item, "before"), place_in(item, "after")};
            if (!first) {
                const auto root = std::find_if(root_names.begin(), root_names.end(), [&](const auto& n) { return n.second == text_of(item, "root"); });
                if (root == root_names.end()) return unread();
                change.file.root = root->first;
            }
            changes.push_back(std::move(change));
        }
    if (std::any_of(files.begin(), files.end(), [&](const FileMove& m) { return !inside_project(place(m.from)) || !inside_project(place(m.to)); })
        || std::any_of(changes.begin(), changes.end(), [](const Change& c) { return !inside_project(c.file); }))
        return unread();
    // A folder made a link since: nothing goes through it.
    Places places(project);
    for (const auto& m : files)
        for (const auto* name : {&m.from, &m.to})
            if (!places.why_not(place(*name)).empty()) trouble.push_back(*name);
    std::string why;
    const auto rename = [&](const fs::path& from, const fs::path& to, const std::string& file) {
        fs::create_directories(to.parent_path(), ec);
        if (!rename_file(from, to, why)) trouble.push_back(file);
    };
    const auto old_place = [&](const std::size_t i) { return source_file(project, place(files[i].from)); };
    const auto new_place = [&](const std::size_t i) { return source_file(project, place(files[i].to)); };
    const bool crossed = crossed_names(files);
    if (trouble.empty() && crossed) {
        // Being given their new names: those that have them aside again.
        // Then all are aside or never went.
        if (fs::exists(folder / "placing", ec)) {
            for (std::size_t i = 0; i < files.size(); ++i)
                if (!fs::exists(aside_of(old_place(i), i), ec) && fs::exists(new_place(i), ec)) rename(new_place(i), aside_of(old_place(i), i), files[i].from);
            if (trouble.empty() && !remove_file(folder / "placing")) trouble.push_back(utf8(folder / "placing"));
        }
    } else if (trouble.empty()) {
        for (std::size_t i = files.size(); i-- > 0;) {
            if (!fs::exists(new_place(i), ec)) continue;
            // Both names there: it never went. Its name in another case: back.
            if (fs::exists(old_place(i), ec) && !fs::equivalent(old_place(i), new_place(i), ec)) continue;
            rename(new_place(i), old_place(i), files[i].from);
        }
    }
    if (trouble.empty())
        for (std::size_t i = 0; i < files.size(); ++i)
            if (const auto aside = aside_of(old_place(i), i); fs::exists(aside, ec)) rename(aside, old_place(i), files[i].from);
    if (trouble.empty() && !first) (void)spell_folders(project, names_of(files, &FileMove::from), why); // a name's case alone hinders nothing
    bool texts_there = false;
    const auto texts = apart || !trouble.empty() || changes.empty() ? std::nullopt : read_whole(folder / "texts", &texts_there);
    const auto copy = [&](const Change& change, const bool of_after, bool& there) -> std::optional<std::string> {
        if (apart) return read_whole(folder / (change.number + (of_after ? ".after" : ".before")), &there);
        there = texts_there && !texts;
        const auto [at, size] = of_after ? change.after : change.before;
        if (!texts || at > texts->size() || size > texts->size() - at) return std::nullopt;
        return texts->substr(at, size);
    };
    if (trouble.empty())
        for (const auto& change : changes) {
            const auto name = shown_name(change.file);
            bool there = false, there_too = false;
            const auto before = copy(change, false, there), after = copy(change, true, there_too);
            if (!before || !after) { // held by another program: the next time; gone: nothing to put back with
                (there || there_too ? trouble : since).push_back(name);
                continue;
            }
            if (!places.why_not(change.file).empty()) {
                trouble.push_back(name);
                continue;
            }
            const auto file = source_file(project, change.file);
            const auto now = read_whole(file, &there);
            if (!now) {
                if (there) trouble.push_back(name); // not known what is in it: the journal waits
            } else if (now != *before && now != *after) {
                since.push_back(name);
            } else if (now == *after) {
                const auto replaced = replace_file(file, *after, *before);
                if (replaced == Replaced::failed) trouble.push_back(name);
                else if (replaced == Replaced::changed) since.push_back(name);
            }
        }
    if (!trouble.empty()) return trf("a move of files was cut short, and these could not be put back: %s", listed(trouble).c_str());
    drop_journal(project);
    if (!since.empty()) return trf("a move of files was cut short and is put back; these changed since and stay as they are, look at their references: %s", listed(since).c_str());
    return tr("a move of files was cut short: the files and references are put back as they were");
}

} // namespace

bool apply_move(const Project& project, const MovePlan& plan, std::string& error) {
    if (!plan.ok()) {
        error = plan.error;
        return false;
    }
    const MoveLock lock(project);
    if (!lock.held()) {
        error = lock.why();
        return false;
    }
    // One before it that could not be wholly put back: its journal has what
    // was in the files, so that first.
    if (move_under_way(project)) {
        error = recover_held(project);
        return false;
    }
    std::error_code ec;
    std::map<std::string, std::string> back; // new name: old name
    if (!plan.files_there)
        for (const auto& m : plan.files) back[m.to] = m.from;
    std::vector<Rewrite> rewrites;
    for (const auto& change : plan.changes) {
        if (change.before == change.after) continue;
        auto file = change.file;
        if (const auto it = file.root == Root::content ? back.find(file.path) : back.end(); it != back.end()) file.path = it->second;
        rewrites.push_back({std::move(file), &change});
    }
    const auto in_content = [&](const std::string& name) { return source_file(project, {Root::content, name}); };
    // Still as planned?
    const auto changed_meanwhile = [&](const FileChange& change) { return trf("%s changed meanwhile: look at the changes again", shown_name(change.file).c_str()); };
    Places places(project);
    for (const auto& r : rewrites) {
        if (error = places.why_not(r.file); !error.empty()) return false;
        bool there = false;
        if (const auto now = read_whole(source_file(project, r.file), &there); now != r.change->before) {
            error = !now && there ? trf("%s cannot be read", shown_name(r.file).c_str()) : changed_meanwhile(*r.change);
            return false;
        }
    }
    std::set<std::string> going;
    for (const auto& m : plan.files) going.insert(core::fold_case(m.from));
    if (!plan.files_there)
        for (const auto& m : plan.files) {
            for (const auto* name : {&m.from, &m.to})
                if (error = places.why_not({Root::content, *name}); !error.empty()) return false;
            if (!fs::is_regular_file(in_content(m.from), ec)) {
                error = trf("no such file: %s", m.from.c_str());
                return false;
            }
            // Its own name in another case, or one of the files that go.
            if (!going.contains(core::fold_case(m.to)) && fs::exists(in_content(m.to), ec)) {
                error = trf("there is a file of this name: %s", m.to.c_str());
                return false;
            }
        }
    if (!write_journal(project, plan, rewrites)) {
        drop_journal(project);
        error = trf("%s cannot be written", utf8(journal_folder(project)).c_str());
        return false;
    }
    std::vector<fs::path> made;
    std::size_t changed = 0;
    // The files that go; those that take each other's names first aside.
    struct Step {
        fs::path from, to;
    };
    std::vector<Step> steps;
    const bool crossed = !plan.files_there && crossed_names(plan.files);
    const auto placing = journal_folder(project) / "placing";
    if (!plan.files_there)
        for (std::size_t i = 0; i < plan.files.size(); ++i) {
            const auto from = in_content(plan.files[i].from);
            steps.push_back({from, crossed ? aside_of(from, i) : in_content(plan.files[i].to)});
        }
    if (crossed)
        for (std::size_t i = 0; i < plan.files.size(); ++i) steps.push_back({steps[i].to, in_content(plan.files[i].to)});
    std::size_t stepped = 0;
    const auto put_back = [&] {
        bool whole = true, named = true; // named: each file under its old name again
        std::string why;
        while (stepped > 0) {
            if (crossed && stepped == plan.files.size() && !remove_file(placing)) {
                whole = named = false;
                break;
            }
            --stepped;
            if (rename_file(steps[stepped].to, steps[stepped].from, why)) continue;
            whole = false;
            if (!crossed) continue;
            named = false; // the names of the rest hang on this one
            break;
        }
        std::vector<std::string> since;
        while (changed > 0) {
            const auto& r = rewrites[--changed];
            const auto replaced = named ? replace_file(source_file(project, r.file), r.change->after, r.change->before) : Replaced::failed;
            if (replaced == Replaced::failed) whole = false;
            else if (replaced == Replaced::changed) since.push_back(shown_name(r.file));
        }
        if (named && !plan.files_there) (void)spell_folders(project, names_of(plan.files, &FileMove::from), why);
        for (const auto& folder : made) fs::remove(folder, ec); // empty ones only
        if (!since.empty()) error += " " + trf("These changed meanwhile and stay as they are, look at their references: %s.", listed(since).c_str());
        // Not all of it: the journal stays for the next opening.
        if (whole) drop_journal(project);
        else error += " " + std::string(tr("Not everything could be put back: it will be when the project is opened again."));
    };
    for (; changed < rewrites.size(); ++changed) {
        const auto& r = rewrites[changed];
        const auto replaced = replace_file(source_file(project, r.file), r.change->before, r.change->after);
        if (replaced == Replaced::done) continue;
        error = replaced == Replaced::changed ? changed_meanwhile(*r.change) : trf("%s cannot be written", shown_name(r.change->file).c_str());
        put_back();
        return false;
    }
    fs::path last_into;
    for (; stepped < steps.size(); ++stepped) {
        const auto& step = steps[stepped];
        if (crossed && stepped == plan.files.size() && !write_note(placing, "")) {
            error = trf("%s cannot be written", utf8(placing).c_str());
            put_back();
            return false;
        }
        if (auto into = step.to.parent_path(); into != last_into) {
            for (auto& folder : missing_folders(step.to)) made.push_back(std::move(folder));
            fs::create_directories(into, ec);
            last_into = std::move(into);
        }
        std::string why;
        if (!rename_file(step.from, step.to, why)) {
            error = trf("%s cannot be renamed: %s", utf8(step.from).c_str(), why.c_str());
            put_back();
            return false;
        }
    }
    if (!plan.files_there && !spell_folders(project, names_of(plan.files, &FileMove::to), error)) {
        put_back();
        return false;
    }
    drop_journal(project);
    // The folders the files left empty behind them.
    if (!plan.files_there)
        for (const auto& m : plan.files)
            for (auto folder = in_content(m.from).parent_path(); folder != project.content() && fs::is_directory(folder, ec) && fs::is_empty(folder, ec);
                 folder = folder.parent_path())
                if (!fs::remove(folder, ec)) break;
    return true;
}

std::vector<Lost> lost_files(const References& references, const std::vector<std::string>& gone) {
    // The files as they were with them; each name of a place looked up once.
    ContentFiles before = references.content();
    std::map<std::string, Lost> lost;
    for (const auto& g : gone) {
        if (before.has(g)) continue; // back again
        before.add(g);
        lost[core::fold_case(g)].file = g;
    }
    std::unordered_map<std::string, Lost*> known;
    for (const auto* read : references.files()) {
        const auto from_where = std::to_string(static_cast<int>(read->file.root)) + "|" + core::fold_case(beside(read->file)) + "|";
        for (const auto& r : read->references) {
            auto [it, fresh] = known.try_emplace(from_where + (as_imported(r.look) ? core::fold_case(read->file.path) : std::string()) + std::to_string(static_cast<int>(r.look)) + "|" + r.text);
            if (fresh)
                if (const auto led = before.find(read->file, r.look, r.text); led.where == Found::Where::content)
                    if (const auto at = lost.find(core::fold_case(led.path)); at != lost.end()) it->second = &at->second;
            if (!it->second) continue;
            // One held in memory has no place in a text (scene_references).
            const bool in_memory = r.line == 0 && r.what != kept_block_name;
            if (read->own && (r.written != Written::binary || in_memory)) ++it->second->references;
            else ++it->second->left;
        }
    }
    std::vector<Lost> out;
    for (auto& [_, l] : lost)
        if (l.references + l.left > 0) out.push_back(std::move(l));
    return out;
}

MoveTexts::~MoveTexts() { close(); }

void MoveTexts::close() {
    if (file_ == -1) return;
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(file_));
#else
    ::close(static_cast<int>(file_));
#endif
    file_ = -1;
}

bool MoveTexts::take(const Project& project, MovePlan& done) {
    close();
    sizes_.clear();
    std::error_code ec;
    fs::create_directories(project.library(), ec);
    static std::atomic<unsigned> counter{0};
#ifdef _WIN32
    const auto file = project.library() / ("undo-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(++counter) + ".tmp");
    // The folder may be deleted under it: the texts are read all the same.
    const auto handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                                    FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (handle != INVALID_HANDLE_VALUE) file_ = reinterpret_cast<std::intptr_t>(handle);
#else
    const auto file = project.library() / ("undo-" + std::to_string(getpid()) + "-" + std::to_string(++counter) + ".tmp");
    file_ = ::open(file.c_str(), O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
    if (file_ != -1) unlink(file.c_str());
#endif
    const auto put = [&](const std::string& text) {
        for (std::size_t at = 0; at < text.size();) {
            const auto piece = std::min<std::size_t>(text.size() - at, std::size_t{1} << 26);
#ifdef _WIN32
            DWORD n = 0;
            if (!WriteFile(reinterpret_cast<HANDLE>(file_), text.data() + at, static_cast<DWORD>(piece), &n, nullptr) || n == 0) return false;
#else
            const auto n = ::write(static_cast<int>(file_), text.data() + at, piece);
            if (n <= 0) return false;
#endif
            at += static_cast<std::size_t>(n);
        }
        return true;
    };
    bool whole = file_ != -1;
    for (auto& change : done.changes) {
        whole = whole && put(change.before) && put(change.after);
        sizes_.emplace_back(change.before.size(), change.after.size());
        change.before = change.after = {};
    }
    if (whole) return true;
    close();
    sizes_.clear();
    for (auto& change : done.changes) change.exact = false;
    return false;
}

void MoveTexts::give(MovePlan& done) const {
    if (file_ == -1 || sizes_.size() != done.changes.size()) return;
    std::uint64_t at = 0;
    const auto get = [&](std::string& text, const std::size_t size) {
        text.resize(size);
        for (std::size_t got = 0; got < size;) {
            const auto piece = std::min<std::size_t>(size - got, std::size_t{1} << 26);
#ifdef _WIN32
            OVERLAPPED from{};
            from.Offset = static_cast<DWORD>(at);
            from.OffsetHigh = static_cast<DWORD>(at >> 32);
            DWORD n = 0;
            if (!ReadFile(reinterpret_cast<HANDLE>(file_), text.data() + got, static_cast<DWORD>(piece), &n, &from) || n == 0) return false;
#else
            const auto n = pread(static_cast<int>(file_), text.data() + got, piece, static_cast<off_t>(at));
            if (n <= 0) return false;
#endif
            got += static_cast<std::size_t>(n);
            at += static_cast<std::uint64_t>(n);
        }
        return true;
    };
    bool whole = true;
    for (std::size_t i = 0; i < done.changes.size(); ++i) {
        auto& change = done.changes[i];
        whole = whole && get(change.before, sizes_[i].first) && get(change.after, sizes_[i].second);
        if (!whole) change.exact = false; // by the places
    }
}

MovePlan plan_back(const Project& project, const MovePlan& done) {
    MovePlan plan;
    plan.files_there = done.files_there; // then they stay where the hand put them: the names alone go back
    for (const auto& m : done.files) plan.files.push_back({m.to, m.from});
    plan.asked = done.asked;
    plan.names = NameChange({}, plan.files);
    const auto turned = [](std::vector<NamePlace> places) {
        for (auto& p : places) std::swap(p.was, p.now);
        return places;
    };
    for (const auto& change : done.changes) {
        FileChange back{.file = done.files_there ? change.file : plan.names.moved(change.file), .places = turned(change.places), .exact = change.exact};
        if (change.held) back.held = turned(*change.held);
        bool there = false;
        const auto now = read_whole(source_file(project, change.file), &there);
        if (!now && there) {
            plan.error = trf("%s cannot be read", shown_name(change.file).c_str());
            return plan;
        }
        if (change.exact && now.value_or("") == change.after) {
            back.before = change.after;
            back.after = change.before;
            back.references = change.references;
        } else {
            // Written since, by the editor (then it has what that held) or by
            // another program: the names at the move's places alone.
            back.before = back.after = now.value_or("");
            back.exact = false;
            if (now) {
                const auto read = read_references(change.file, *now);
                if (!read.error.empty()) plan.unread.push_back(shown_name(change.file) + ": " + read.error);
                const auto names = names_back(read.references, change.held ? *change.held : change.places);
                for (const auto i : names.left) {
                    const auto& r = read.references[i];
                    plan.left.push_back({.file = back.file, .text = r.text, .line = r.line, .object = r.object});
                }
                if (names.count > 0) {
                    std::string why;
                    auto after = rewrite_references(change.file, *now, names.texts, why, &read);
                    if (!after) {
                        plan.error = trf("the references in %s cannot be rewritten: %s", shown_name(change.file).c_str(), why.c_str());
                        return plan;
                    }
                    back.after = std::move(*after);
                    back.references = names.count;
                    back.exact = true;
                }
            }
        }
        for (const auto& p : back.places)
            if (const std::pair name{p.was, p.now}; p.was != p.now && std::find(back.names.begin(), back.names.end(), name) == back.names.end() && back.names.size() < 100)
                back.names.push_back(name);
        plan.changes.push_back(std::move(back));
    }
    return plan;
}

std::string recover_move(const Project& project) {
    std::error_code ec;
    // Texts of the undo (MoveTexts) that a fall of the power left; one that
    // another program holds now it reads all the same.
    std::vector<fs::path> left;
    for (auto it = fs::directory_iterator(project.library(), ec); !ec && it != fs::directory_iterator(); it.increment(ec))
        if (const auto name = it->path().filename().native(); name.starts_with(fs::path("undo-").native()) && it->path().extension() == ".tmp") left.push_back(it->path());
    for (const auto& file : left) fs::remove(file, ec);
    if (!fs::exists(journal_folder(project), ec)) return {};
    // Another program's, under way now: it ends it itself.
    const MoveLock lock(project);
    return lock.held() ? recover_held(project) : lock.why();
}

void on_move_step(std::function<void()> hook) { step_hook() = std::move(hook); }

} // namespace openrts::project
