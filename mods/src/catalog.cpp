// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/mods/catalog.hpp>

#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>

#include <openrts/core/core.hpp>
#include <openrts/core/mod_list.hpp>
#include <openrts/core/virtual_path.hpp>
#include <openrts/core/zip_archive.hpp>
#include <openrts/ui/text.hpp>

namespace openrts::mods {

namespace fs = std::filesystem;
using ui::tr;
using ui::trf;

namespace {

// A child of `folder` by name, its case ignored (an installation copied
// from Windows to a case-sensitive disk).
std::optional<fs::path> find_child(const fs::path& folder, const std::string& name) {
    std::error_code error;
    if (fs::exists(folder / core::utf8_path(name), error)) return folder / core::utf8_path(name);
    const auto wanted = core::fold_case(name);
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        if (core::fold_case(core::path_text(entry.path().filename())) == wanted) return entry.path();
    }
    return std::nullopt;
}

std::string stem_of(const fs::path& location, const bool archive) {
    return core::path_text(archive ? location.stem() : location.filename());
}

bool is_zip(const fs::path& path) {
    return core::fold_case(core::path_text(path.extension())) == ".zip";
}

// The packs' folders, in the VFS's order (installation.cpp mounts them so).
std::vector<std::pair<fs::path, std::string>> pack_folders(const fs::path& root) {
    std::vector<std::pair<fs::path, std::string>> out;
    std::error_code error;
    if (fs::is_directory(core::own_packs_directory(), error)) out.emplace_back(core::own_packs_directory(), "openRTS");
    if (const auto packs = find_child(root, "PACKS")) {
        if (const auto base = find_child(*packs, "base")) out.emplace_back(*base, "PACKS/base");
        if (const auto patch = find_child(*packs, "patch")) out.emplace_back(*patch, "PACKS/patch");
    }
    return out;
}

// The packs of a folder with a mod.json5 at their root, by name. Only the
// central directory is read for the rest.
std::vector<fs::path> script_packs(const fs::path& folder) {
    std::vector<fs::path> out;
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(folder, error)) {
        if (!entry.is_regular_file(error) || !is_zip(entry.path())) continue;
        std::string why;
        const auto zip = core::ZipReader::open(entry.path(), why);
        if (!zip) continue;
        const bool manifest = std::any_of(zip->entries().begin(), zip->entries().end(),
                                          [](const core::ZipEntry& e) { return core::fold_case(e.name) == "mod.json5"; });
        if (manifest) out.push_back(entry.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace

std::optional<ModSource> open_mod(const fs::path& location, const std::string& expected_id, std::string from, std::vector<std::string>& problems) {
    std::error_code error;
    const bool archive = !fs::is_directory(location, error);
    auto files = std::make_shared<core::Vfs>();
    const core::VfsMountOptions options{.layer = core::VfsLayer::mod, .name = stem_of(location, archive)};
    if (archive) files->mount_zip(location, options);
    else files->mount_directory(location, options);
    files->build_index();
    const auto manifest_path = *core::VirtualPath::parse("mod.json5");
    if (!files->exists(manifest_path)) return std::nullopt; // a plain VFS mod
    std::string why;
    const auto text = files->read(manifest_path, &why);
    if (!text) {
        problems.push_back(trf("mod %s: mod.json5 not read: %s", core::path_text(location.filename()).c_str(), why.c_str()));
        return std::nullopt;
    }
    auto manifest = parse_manifest(*text, why);
    if (!manifest) {
        problems.push_back(trf("mod %s: %s", core::path_text(location.filename()).c_str(), why.c_str()));
        return std::nullopt;
    }
    if (!expected_id.empty() && manifest->id != expected_id) {
        problems.push_back(trf("mod %s: its mod.json5 has the id \"%s\": the folder's or the archive's name and the id must be the same",
                               core::path_text(location.filename()).c_str(), manifest->id.c_str()));
        return std::nullopt;
    }
    return ModSource{.manifest = std::move(*manifest), .location = location, .archive = archive, .from = std::move(from), .files = std::move(files)};
}

Catalog player_mods(const fs::path& root, const core::InstallationConfig& config) {
    Catalog out;
    if (const auto mods = find_child(root, "MODS_OPENRTS")) {
        for (const auto& name : config.mods) {
            const auto location = find_child(*mods, name);
            if (!location) continue;
            std::error_code error;
            const bool archive = !fs::is_directory(*location, error);
            if (auto mod = open_mod(*location, stem_of(*location, archive), "MODS_OPENRTS", out.problems)) out.mods.push_back(std::move(*mod));
        }
    }
    for (const auto& [folder, from] : pack_folders(root)) {
        for (const auto& pack : script_packs(folder)) {
            if (auto mod = open_mod(pack, {}, from, out.problems)) out.mods.push_back(std::move(*mod));
        }
    }
    return out;
}

namespace {

// A file at the mod's root, its name's case ignored: read from the folder
// itself or the archive, no index of the whole mod made for it.
class RootFiles {
public:
    RootFiles(const fs::path& location, std::string& problem) {
        std::error_code error;
        if (fs::is_directory(location, error)) {
            for (const auto& entry : fs::directory_iterator(location, error)) {
                std::error_code e;
                if (entry.is_regular_file(e)) files_.push_back(entry.path());
            }
            return;
        }
        std::string why;
        zip_ = core::ZipReader::open(location, why);
        if (!zip_) problem = trf("the archive does not open: %s", why.c_str());
    }
    [[nodiscard]] std::optional<std::string> read(const std::string_view name) const {
        if (zip_) {
            for (const auto& entry : zip_->entries()) {
                std::string why;
                if (core::fold_case(entry.name) == name) return zip_->read(entry, why);
            }
            return std::nullopt;
        }
        for (const auto& file : files_) {
            if (core::fold_case(core::path_text(file.filename())) != name) continue;
            std::ifstream in(file, std::ios::binary);
            return std::string(std::istreambuf_iterator<char>(in), {});
        }
        return std::nullopt;
    }

private:
    std::vector<fs::path> files_;
    std::optional<core::ZipReader> zip_;
};

[[nodiscard]] std::string trimmed(const std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return std::string(text.substr(first, text.find_last_not_of(" \t\r") - first + 1));
}

// openrts-pack.ini's Name and Version (docs/vfs.md, "Archives").
void read_pack(const std::string_view text, InstalledMod& mod) {
    for (std::size_t at = 0; at < text.size();) {
        const auto end = (std::min)(text.find('\n', at), text.size());
        auto line = text.substr(at, end - at);
        at = end + 1;
        line = line.substr(0, line.find(';'));
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) continue;
        const auto key = core::fold_case(trimmed(line.substr(0, equals)));
        if (key == "name") mod.name = trimmed(line.substr(equals + 1));
        if (key == "version") mod.version = trimmed(line.substr(equals + 1));
    }
}

void describe(const fs::path& location, InstalledMod& mod) {
    const RootFiles files(location, mod.problem);
    if (const auto text = files.read("mod.json5")) {
        mod.script = true;
        std::string why;
        const auto manifest = parse_manifest(*text, why);
        if (!manifest) {
            mod.problem = why;
            return;
        }
        mod.name = manifest->name;
        mod.version = manifest->version;
        std::error_code error;
        const auto id = core::path_text(fs::is_directory(location, error) ? location.filename() : location.stem());
        if (manifest->id != id) mod.problem = trf("its id is \"%s\": the folder or the .zip must have that name", manifest->id.c_str());
        else mod.problem = api_mismatch(*manifest);
    } else if (const auto pack = files.read("openrts-pack.ini")) {
        read_pack(*pack, mod);
    }
}

} // namespace

std::vector<InstalledMod> installed_mods(const fs::path& root) {
    std::vector<InstalledMod> out;
    core::InstallationConfig config;
    config.mods = core::listed_mods(root);
    const auto folder = find_child(root, "MODS_OPENRTS");
    for (const auto& name : config.mods) {
        InstalledMod mod{.file = name, .on = true, .there = false};
        if (folder) {
            if (const auto location = find_child(*folder, name)) {
                mod.there = true;
                describe(*location, mod);
            }
        }
        out.push_back(std::move(mod));
    }
    auto rest = core::unlisted_mods(root, config);
    std::sort(rest.begin(), rest.end(), [](const auto& a, const auto& b) { return core::fold_case(a) < core::fold_case(b); });
    for (auto& name : rest) {
        InstalledMod mod{.file = std::move(name)};
        if (folder) describe(*folder / core::utf8_path(mod.file), mod);
        out.push_back(std::move(mod));
    }
    return out;
}

Catalog server_mods(const fs::path& root, const std::vector<std::string>& ids) {
    Catalog out;
    std::vector<ModSource> packs;
    bool packs_read = false;
    const auto mods_folder = find_child(root, "MODS_OPENRTS");
    for (const auto& id : ids) {
        if (!valid_mod_id(id)) {
            out.problems.push_back(trf("mod \"%s\": not a mod's id (letters a-z, digits and _)", id.c_str()));
            continue;
        }
        std::optional<ModSource> found;
        if (mods_folder) {
            for (const auto& name : {id, id + ".zip"}) {
                const auto location = find_child(*mods_folder, name);
                if (!location) continue;
                found = open_mod(*location, id, "MODS_OPENRTS", out.problems);
                if (found) break;
            }
        }
        if (!found) {
            if (!packs_read) {
                packs_read = true;
                std::vector<std::string> ignored;
                for (const auto& [folder, from] : pack_folders(root)) {
                    for (const auto& pack : script_packs(folder)) {
                        if (auto mod = open_mod(pack, {}, from, ignored)) packs.push_back(std::move(*mod));
                    }
                }
            }
            for (const auto& pack : packs) {
                if (pack.manifest.id == id) {
                    found = pack;
                    break;
                }
            }
        }
        if (!found) {
            out.problems.push_back(trf("mod %s: not found in MODS_OPENRTS nor among the packs", id.c_str()));
            continue;
        }
        out.mods.push_back(std::move(*found));
    }
    return out;
}

Catalog load_order(Catalog catalog) {
    Catalog out;
    out.problems = std::move(catalog.problems);
    // Each id once (the first), only those this openRTS runs.
    std::vector<ModSource> mods;
    std::set<std::string> seen;
    for (auto& mod : catalog.mods) {
        if (!seen.insert(mod.manifest.id).second) {
            out.problems.push_back(trf("mod %s: given twice, the first one taken (%s)", mod.manifest.id.c_str(), core::path_text(mod.location).c_str()));
            continue;
        }
        if (const auto why = api_mismatch(mod.manifest); !why.empty()) {
            out.problems.push_back(trf("mod %s is not loaded: %s", mod.manifest.id.c_str(), why.c_str()));
            continue;
        }
        mods.push_back(std::move(mod));
    }
    // Missing or too old dependencies, until nothing more falls out.
    for (bool changed = true; changed;) {
        changed = false;
        std::map<std::string, const ModSource*> by_id;
        for (const auto& mod : mods) by_id[mod.manifest.id] = &mod;
        for (auto it = mods.begin(); it != mods.end(); ++it) {
            std::string why;
            for (const auto& [id, lowest] : it->manifest.dependencies) {
                const auto found = by_id.find(id);
                if (found == by_id.end()) {
                    why = trf("mod %s is not loaded: its dependency %s is missing or not loaded", it->manifest.id.c_str(), id.c_str());
                    break;
                }
                if (!lowest.empty() && compare_versions(found->second->manifest.version, lowest) < 0) {
                    why = trf("mod %s is not loaded: it needs %s %s or newer, there is %s", it->manifest.id.c_str(), id.c_str(), lowest.c_str(),
                              found->second->manifest.version.c_str());
                    break;
                }
            }
            if (!why.empty()) {
                out.problems.push_back(why);
                mods.erase(it);
                changed = true;
                break;
            }
        }
    }
    // Dependencies first, else the list's order (a tie by id).
    std::vector<bool> placed(mods.size(), false);
    std::set<std::string> done;
    for (;;) {
        // The earliest ready one in the list (the list holds each id once,
        // so its order decides; packs come sorted by name).
        std::optional<std::size_t> next;
        for (std::size_t i = 0; i < mods.size() && !next; ++i) {
            if (placed[i]) continue;
            const bool ready = std::all_of(mods[i].manifest.dependencies.begin(), mods[i].manifest.dependencies.end(),
                                           [&](const auto& d) { return done.contains(d.first); });
            if (ready) next = i;
        }
        if (!next) break;
        placed[*next] = true;
        done.insert(mods[*next].manifest.id);
        out.mods.push_back(std::move(mods[*next]));
    }
    // What is left waits on a cycle: name it.
    std::map<std::string, const ModSource*> left;
    for (std::size_t i = 0; i < mods.size(); ++i) {
        if (!placed[i]) left[mods[i].manifest.id] = &mods[i];
    }
    std::set<std::string> told;
    for (const auto& [id, mod] : left) {
        if (told.contains(id)) continue;
        // Walk the first dependency still left until one repeats.
        std::vector<std::string> path{id};
        std::string at = id;
        for (;;) {
            const auto* m = left.at(at);
            std::string next;
            for (const auto& [dep, _] : m->manifest.dependencies) {
                if (left.contains(dep)) {
                    next = dep;
                    break;
                }
            }
            if (next.empty()) break;
            const auto repeat = static_cast<std::size_t>(std::find(path.begin(), path.end(), next) - path.begin());
            const bool cycle_found = repeat < path.size();
            path.push_back(next);
            if (cycle_found) {
                std::string cycle;
                for (auto p = repeat; p < path.size(); ++p) cycle += (cycle.empty() ? "" : " → ") + path[p];
                for (auto p = repeat; p < path.size(); ++p) told.insert(path[p]);
                out.problems.push_back(trf("mods in a cycle of dependencies are not loaded: %s", cycle.c_str()));
                break;
            }
            at = next;
        }
    }
    for (const auto& [id, mod] : left) {
        if (!told.contains(id)) out.problems.push_back(trf("mod %s is not loaded: it depends on mods in a cycle", id.c_str()));
    }
    return out;
}

namespace {

// FNV-1a over what tells a file changed.
void stamp_add(std::uint64_t& hash, const void* data, const std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
}

void stamp_file(std::uint64_t& hash, const fs::path& file, const std::string& name) {
    std::error_code error;
    const auto size = fs::file_size(file, error);
    const auto time = fs::last_write_time(file, error).time_since_epoch().count();
    stamp_add(hash, name.data(), name.size());
    stamp_add(hash, &size, sizeof size);
    stamp_add(hash, &time, sizeof time);
}

} // namespace

std::uint64_t script_stamp(const ModSource& mod) {
    std::uint64_t hash = 14695981039346656037ull;
    std::error_code error;
    if (!fs::exists(mod.location, error)) return 0;
    if (mod.archive) {
        stamp_file(hash, mod.location, "archive");
        return hash == 0 ? 1 : hash;
    }
    // Only the script folders: a mod's models and textures may be thousands of files.
    for (const char* name : {"mod.json5", "locale", "shared", "server", "client", "components", "native"}) {
        const auto found = find_child(mod.location, name);
        if (!found) continue;
        if (!fs::is_directory(*found, error)) {
            stamp_file(hash, *found, name);
            continue;
        }
        std::vector<std::pair<std::string, fs::path>> files;
        for (fs::recursive_directory_iterator it(*found, error), end; !error && it != end; it.increment(error)) {
            if (it->is_regular_file(error)) files.emplace_back(core::path_text(it->path().lexically_relative(mod.location)), it->path());
        }
        std::sort(files.begin(), files.end());
        for (const auto& [relative, file] : files) stamp_file(hash, file, relative);
    }
    return hash == 0 ? 1 : hash;
}

void apply_saved_settings(Manifest& manifest, const fs::path& folder, std::vector<std::string>& problems) {
    const auto file = folder / core::utf8_path(manifest.id + ".json5");
    std::error_code error;
    if (manifest.settings.empty() || !fs::exists(file, error)) return;
    std::ifstream in(file, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto parsed = core::json5::parse(text);
    if (!parsed.ok() || !parsed.value->is_object()) {
        problems.push_back(trf("mod %s: its settings (%s) not read: %s", manifest.id.c_str(), core::path_text(file).c_str(),
                               parsed.ok() ? tr("an object { name: value } expected") : parsed.error.c_str()));
        return;
    }
    for (const auto& [name, value] : parsed.value->members) {
        const auto it = std::find_if(manifest.settings.begin(), manifest.settings.end(), [&](const Setting& s) { return s.name == name; });
        if (it == manifest.settings.end()) continue; // a setting the mod no longer has
        if (!it->fits(value)) {
            problems.push_back(trf("mod %s: the setting %s = %s does not fit it any more: its default kept", manifest.id.c_str(), name.c_str(),
                                   value_text(value).c_str()));
            continue;
        }
        it->value = value;
    }
}

bool save_settings(const std::string& id, const std::vector<Setting>& settings, const fs::path& folder, std::string& error) {
    core::json5::Value object;
    object.kind = core::json5::Kind::object;
    for (const auto& setting : settings) {
        if (!same_value(setting.initial, setting.value)) object.members.emplace_back(setting.name, setting.value);
    }
    const auto file = folder / core::utf8_path(id + ".json5");
    std::error_code failed;
    if (object.members.empty()) {
        fs::remove(file, failed);
        return true;
    }
    fs::create_directories(folder, failed);
    const auto temporary = fs::path(file).concat(".new");
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out << "// " << id << ": " << tr("the settings chosen for this mod (its window); the rest are mod.json5's") << '\n'
            << core::json5::write(object) << '\n';
        if (!out) {
            error = trf("%s not written", core::path_text(temporary).c_str());
            return false;
        }
    }
    fs::rename(temporary, file, failed);
    if (failed) {
        error = trf("%s not written: %s", core::path_text(file).c_str(), failed.message().c_str());
        return false;
    }
    return true;
}

} // namespace openrts::mods
