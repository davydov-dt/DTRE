// The copies of what is not saved (project/autosave.hpp, docs/editor.md,
// "Autosave"): whole or not there at all, two editors at once, one damaged in
// every way, one older than the project's files, one of another version; the
// build and the packing never see them.

#include <openrts/core/json5.hpp>
#include <openrts/project/autosave.hpp>
#include <openrts/project/build.hpp>
#include <openrts/project/project.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "test_temp.hpp"

using namespace openrts;
namespace fs = std::filesystem;
using project::AutosaveFile;
using project::AutosaveStore;

namespace {

int failures = 0;
void check(const bool condition, const std::string& text) {
    if (condition) return;
    ++failures;
    std::cerr << "failed: " << text << '\n';
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
void write(const fs::path& file, const std::string& bytes) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
}
// Every file of a folder with its bytes.
std::map<std::string, std::string> tree(const fs::path& folder) {
    std::map<std::string, std::string> out;
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(folder, ec))
        if (entry.is_regular_file()) out[entry.path().lexically_relative(folder).generic_string()] = read(entry.path());
    return out;
}

AutosaveStore::Make file(std::string path, std::string bytes) {
    return [path = std::move(path), bytes = std::move(bytes)] { return std::vector<AutosaveFile>{{.path = path, .bytes = bytes}}; };
}
const project::AutosaveUnit objects{"scene", "Scenes/tiles/0_0.scene.json5"}, ground{"terrain", "0_0"};

} // namespace

int main() {
    std::error_code ec;
    const auto work = tests::test_temp_folder("openrts_autosave_test");
    fs::remove_all(work, ec);
    std::string error;
    const auto made = project::create_project(work / "p", "Auto", "Auto_test", error);
    check(made.has_value(), "a project is made: " + error);
    if (!made) return 1;
    const auto& project = *made;
    const auto folder = project::autosave_folder(project);
    const auto scene_file = project.root / objects.name;
    write(scene_file, "as saved");

    // Two parts as a copy; the store goes as if its editor was killed: the
    // folder stays.
    const auto leave = [&](const std::string& bytes, const std::string& height) {
        AutosaveStore store(project, "test");
        store.put(objects, 1, file(objects.name, bytes));
        store.put(ground, 1, [height] {
            return std::vector<AutosaveFile>{{.path = "Terrain/0_0.terrain.json5", .bytes = "{}"}, {.path = "Terrain/0_0.height.png", .bytes = height}, {.path = "Terrain/0_0.holes.png", .removed = true}};
        });
        core::json5::Value note;
        note.kind = core::json5::Kind::string;
        note.string = "a note";
        store.commit({{objects, 1, note}, {ground, 1, {}}}, {{objects, ground}});
        store.wait();
        const auto done = store.take_done();
        check(done.size() == 1 && done[0].error.empty() && done[0].files == 3, "the copy is made");
        return store.folder();
    };
    const std::string zeros("he\0ight", 7);
    {
        const auto left = leave("not saved", zeros);
        check(!fs::exists(left / "lock"), "a killed editor holds nothing");
        const auto found = project::find_autosave(project);
        check(found.copy && found.copy->folder == left && found.copy->parts.size() == 2 && found.old.empty() && found.log.empty(), "the copy is found");
        if (found.copy && found.copy->parts.size() == 2) {
            const auto& parts = found.copy->parts;
            check(parts[0].unit == objects && parts[0].files.size() == 1 && parts[0].files[0].bytes == "not saved" && parts[0].files[0].path == objects.name && parts[0].note.string == "a note",
                  "the scene as it was");
            check(parts[1].files.size() == 3 && parts[1].files[1].bytes == zeros && !parts[1].files[1].removed && parts[1].files[2].removed, "the ground with its images");
            check(found.copy->ties == std::vector<std::vector<project::AutosaveUnit>>{{objects, ground}}, "what one step changed together");
            const auto ago = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() - found.copy->time;
            check(ago >= 0 && ago < 60, "its time");
        }
        check(read(scene_file) == "as saved" && !fs::exists(project.root / "Terrain" / "0_0.height.png"), "the project's files are not touched");
        // Being looked at, no other editor offers it.
        check(!project::find_autosave(project).copy, "another editor leaves it alone meanwhile");
    }
    // The project's own files changed after it, and what is the same there.
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        write(scene_file, "saved later");
        auto found = project::find_autosave(project);
        check(found.copy && found.copy->parts.size() == 1 && found.copy->parts[0].unit == ground && found.copy->newer == std::vector{objects}, "saved later: that part stays the project's");
        found = {};
        write(scene_file, "not saved");
        write(project.root / "Terrain" / "0_0.terrain.json5", "{}");
        write(project.root / "Terrain" / "0_0.height.png", zeros);
        found = project::find_autosave(project);
        check(!found.copy && found.old.size() == 1 && found.log.size() == 1, "all of it is saved: nothing is offered");
        fs::remove_all(project.root / "Terrain", ec);
        write(scene_file, "as saved");
        fs::remove_all(folder, ec);
    }
    // Damaged in every way: never offered, nothing thrown, said in the log.
    {
        const auto spoiled = [&](const std::string& what, const std::function<void(const fs::path&)>& spoil) {
            const auto left = leave("not saved", zeros);
            spoil(left);
            const auto found = project::find_autosave(project);
            check(!found.copy, what + ": not offered");
            check(found.old == std::vector{left} && found.log.size() == 1, what + ": said, and to go with the next copy");
            fs::remove_all(folder, ec);
        };
        const auto list = [](const fs::path& left) { return left / project::autosave_list_name; };
        const auto stored = [](const fs::path& left, const std::string& bytes) {
            for (const auto& entry : fs::directory_iterator(left))
                if (read(entry.path()) == bytes) return entry.path();
            return fs::path();
        };
        spoiled("a byte of a file", [&](const fs::path& left) { write(stored(left, "not saved"), "not sawed"); });
        spoiled("a file cut short", [&](const fs::path& left) { fs::resize_file(stored(left, zeros), 3); });
        spoiled("a file gone", [&](const fs::path& left) { fs::remove(stored(left, zeros)); });
        spoiled("half the list", [&](const fs::path& left) { fs::resize_file(list(left), fs::file_size(list(left)) / 2); });
        spoiled("an empty list", [&](const fs::path& left) { fs::resize_file(list(left), 0); });
        spoiled("no JSON5", [&](const fs::path& left) { write(list(left), std::string("\0\xff\x13", 3)); });
        spoiled("another file's list", [&](const fs::path& left) { write(list(left), "{ format: \"openrts.project\", version: 1 }"); });
        spoiled("a list of nothing", [&](const fs::path& left) { write(list(left), "{ format: \"openrts.autosave\", version: 1 }"); });
        spoiled("a way out of its folder", [&](const fs::path& left) {
            auto text = read(list(left));
            const auto at = text.find("stored: \"");
            text.replace(at, 10, "stored: \"../../../project.json5");
            write(list(left), text);
        });
        // Its list not written: the editor ended before the first copy was whole.
        const auto left = leave("not saved", zeros);
        fs::remove(list(left));
        const auto found = project::find_autosave(project);
        check(!found.copy && found.old.empty() && found.log.empty() && !fs::exists(folder), "no list: no copy, its files go");
    }
    // Another version's: left alone.
    {
        const auto left = leave("not saved", zeros);
        auto text = read(left / project::autosave_list_name);
        text.replace(text.find("version: 1"), 10, "version: 9");
        write(left / project::autosave_list_name, text);
        const auto before = tree(folder);
        const auto found = project::find_autosave(project);
        check(!found.copy && found.old.empty() && found.log.size() == 1 && tree(folder) == before, "another version's copy is left alone");
        fs::remove_all(folder, ec);
    }
    // Two editors on one project: each its own copy; one's end is not the other's.
    {
        auto one = std::make_unique<AutosaveStore>(project, "one"), two = std::make_unique<AutosaveStore>(project, "two");
        one->put(objects, 1, file(objects.name, "one's"));
        one->commit({{objects, 1, {}}}, {});
        two->put(objects, 1, file(objects.name, "two's"));
        two->commit({{objects, 1, {}}}, {});
        one->wait();
        two->wait();
        check(one->folder() != two->folder(), "folders of their own");
        check(!project::find_autosave(project).copy, "an editor that runs keeps its copy to itself");
        two->look();
        two->wait();
        const auto found = two->take_found();
        check(found && !found->copy && found->old.empty() && found->log.empty(), "nor does one see the other's");
        one->forget();
        one->wait();
        check(!fs::exists(one->folder()) && fs::exists(two->folder() / project::autosave_list_name), "one saves: the other's copy stays");
        one.reset();
        two.reset();
        const auto left = project::find_autosave(project);
        check(left.copy && left.copy->parts.size() == 1 && left.copy->parts[0].files[0].bytes == "two's", "killed: it is offered");
    }
    fs::remove_all(folder, ec);
    // The newest first, the others after it.
    {
        const auto older = leave("older", zeros);
        auto text = read(older / project::autosave_list_name);
        const auto at = text.find("time: ") + 6;
        text.replace(at, text.find(',', at) - at, "1000");
        write(older / project::autosave_list_name, text);
        const auto newer = leave("newer", zeros);
        auto found = project::find_autosave(project);
        check(found.copy && found.copy->folder == newer && found.old.empty() && fs::exists(older), "the newest is offered, the other waits");
        found = {};
        AutosaveStore store(project, "test");
        store.remove({newer});
        store.look();
        store.wait();
        const auto next = store.take_found();
        check(next && next->copy && next->copy->folder == older && !fs::exists(newer), "then the other");
    }
    fs::remove_all(folder, ec);
    // One copy after another: only what changed is written; a part that
    // cannot be made leaves the copy before it whole.
    {
        auto store = std::make_unique<AutosaveStore>(project, "test");
        const auto end = [&] {
            store->wait();
            const auto done = store->take_done();
            return done.empty() ? AutosaveStore::Done{.error = "none"} : done.back();
        };
        store->put(objects, 1, file(objects.name, "first"));
        store->put(ground, 1, file("Terrain/0_0.terrain.json5", "{}"));
        store->commit({{objects, 1, {}}, {ground, 1, {}}}, {});
        check(end().files == 2, "both are written");
        store->put(objects, 2, file(objects.name, "second"));
        store->commit({{objects, 2, {}}, {ground, 1, {}}}, {});
        check(end().files == 1, "then the one that changed");
        check(tree(store->folder()).size() == 2 + 2, "what the list no longer names is gone (the list, the lock, two files)");
        store->put(objects, 3, [] { throw std::runtime_error("cannot be made"); return std::vector<AutosaveFile>{}; });
        store->commit({{objects, 3, {}}, {ground, 1, {}}}, {});
        check(end().error == "cannot be made", "a part not made: said");
        store->commit({{objects, 9, {}}}, {});
        check(!end().error.empty(), "a part never put: said");
        store->put(objects, 4, file(objects.name, "never listed"));
        store->wait();
        store.reset();
        auto found = project::find_autosave(project);
        check(found.copy && found.copy->parts.size() == 2 && found.copy->parts[0].files[0].bytes == "second", "the last whole copy is what is there");
        found = {};
        // The build and its archive know nothing of it.
        write(project.content() / "Auto_test.trk", "SIMISA@@@@@@@@@@JINX0r1t______\nTr_RouteFile ( RouteID ( Auto_test ) )\n");
        write(scene_file, "// openRTS scene\n{\n  format: \"openrts-scene\",\n  version: 1,\n  objects: [\n  ],\n}\n");
        const auto build = [&](const char* name) {
            const auto report = project::build_project(project, {.output = work / name / "Auto_test", .jobs = 2, .version = "test", .rebuild = true});
            check(report.error.empty(), std::string("the build: ") + report.error);
            std::vector<std::string> sources;
            for (const auto& source : report.sources) sources.push_back(source.source.path);
            std::sort(sources.begin(), sources.end());
            return std::pair{sources, tree(work / name / "Auto_test")};
        };
        const auto with = build("with");
        for (const auto& source : with.first) check(source.find("Autosave") == std::string::npos, "a source of the build: " + source);
        fs::remove_all(folder, ec);
        const auto without = build("without");
        check(with.first == without.first && !with.second.empty(), "the sources with a copy there and without");
        std::vector<std::string> names_with, names_without;
        for (const auto& [name, _] : with.second) names_with.push_back(name);
        for (const auto& [name, _] : without.second) names_without.push_back(name);
        check(names_with == names_without, "the route's files with a copy there and without");
        check(read(project.root / ".gitignore").find("Library") != std::string::npos, "git leaves it alone");
    }

    fs::remove_all(work, ec);
    if (failures == 0) std::cout << "project_autosave_test: ok\n";
    return failures == 0 ? 0 : 1;
}
