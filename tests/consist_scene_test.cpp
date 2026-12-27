// The consist editor's train as its pictures place it (docs/consist-editor.md,
// "The 3D view"; editor/consist_scene.hpp), with no window: every car's
// place by the lengths the model reads, a turned car turned, a car whose
// file is not read given its stand-in length, what the consist fastens to
// a car; and the side picture's window on the train: what stands under a
// pixel, where a dragged car lands, the zoom. The scene's key: a car's
// file changed or put where there was none makes another scene at the same
// revision; a length out of all measure in a file is held to the longest.

#include <openrts/core/core.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/consist.hpp>
#include <openrts/editor/consist_scene.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/ui/text.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

namespace editor = openrts::editor;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void write(const std::filesystem::path& file, const std::string& text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

[[nodiscard]] std::string wagon(const char* type, const char* shape, const double length) {
    return std::string("Wagon ( car Type ( ") + type + " ) " + (shape[0] ? std::string("WagonShape ( ") + shape + " ) " : std::string()) + "Size ( 3 4 " +
           std::to_string(length) + " ) Mass ( 20t ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) Coupling ( Type ( Automatic ) ) )";
}

[[nodiscard]] bool near(const float a, const float b) {
    return std::abs(a - b) < 1e-3f;
}

} // namespace

int main() {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    const auto root = std::filesystem::temp_directory_path() / "openrts_consist_scene_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const auto set = root / "TRAINS" / "TRAINSET";
    write(set / "Loco" / "vl.eng", wagon("Engine", "vl.s", 32.0) + " Engine ( vl Type ( Electric ) )");
    write(set / "Loco" / "vl.s", "shape");
    write(set / "Wag" / "box.wag", wagon("Freight", "box.s", 14.5));
    write(set / "Wag" / "box.s", "shape");
    write(set / "Wag" / "ghost.wag", wagon("Carriage", "nowhere.s", 25.0));
    const std::string consist = "Train (\r\n\tTrainCfg ( \"Test\"\r\n\t\tNextWagonUID ( 4 )\r\n"
                                "\t\tEngine (\r\n\t\t\tUiD ( 0 )\r\n\t\t\tEngineData ( vl Loco )\r\n\t\t)\r\n"
                                "\t\tWagon (\r\n\t\t\tWagonData ( box Wag )\r\n\t\t\tUiD ( 1 )\r\n\t\t\tFlip ( )\r\n"
                                "\t\t\tFreightAnim (\r\n\t\t\t\tFreightAnimShape ( load.s 0 )\r\n\t\t\t\tFreightAnimPosition ( 0 1.25 -2 )\r\n\t\t\t)\r\n"
                                "\t\t\tFreightAnim (\r\n\t\t\t\tFreightAnimRemove ( )\r\n\t\t\t\tFreightAnimShape ( own.s 0 )\r\n\t\t\t)\r\n\t\t)\r\n"
                                "\t\tWagon (\r\n\t\t\tWagonData ( gone Wag )\r\n\t\t\tUiD ( 2 )\r\n\t\t)\r\n"
                                "\t\tWagon (\r\n\t\t\tWagonData ( ghost Wag )\r\n\t\t\tUiD ( 3 )\r\n\t\t)\r\n\t)\r\n)\r\n";
    write(root / "TRAINS" / "CONSISTS" / "test.con", consist);

    openrts::core::Vfs vfs;
    vfs.mount_directory(root);
    vfs.build_index();

    editor::UndoStack undo;
    editor::ConsistModel model;
    model.set_undo(&undo);
    model.set_vfs(&vfs);
    check(model.open_game("test").empty() && model.cars().size() == 4, "the consist opened");

    // Nothing open: an empty scene.
    check(editor::consist_scene(editor::ConsistModel{}.document(), {}).cars.empty(), "nothing open: no cars");

    auto scene = editor::consist_scene(model.document(), model.infos(), model.revision());
    check(scene.cars.size() == 4 && scene.revision == model.revision(), "a car for each of the consist's");
    check(scene.key == editor::consist_scene_key(model.infos(), model.revision()) && scene.key != editor::consist_scene_key({}, model.revision()),
          "the scene carries the key of what it was made of");
    // Places: each car by its file's length, the head's front end at 0; a
    // car whose file is not there by the stand-in's.
    const float lengths[] = {32.0f, 14.5f, editor::consist_unread_length, 25.0f};
    float at = 0.0f;
    for (std::size_t i = 0; i < scene.cars.size() && i < 4; ++i) {
        const auto& car = scene.cars[i];
        check(car.index == i && near(car.length, lengths[i]) && near(car.front, at) && near(car.rear, at + lengths[i]) && near(car.centre(), at + 0.5f * lengths[i]),
              "car " + std::to_string(i + 1) + " stands at " + std::to_string(car.front) + " .. " + std::to_string(car.rear));
        at += lengths[i];
    }
    check(near(scene.length, at), "the train's length is the cars' sum: " + std::to_string(scene.length));
    // Against the model's totals: its sum leaves the unread car out.
    check(near(scene.length, static_cast<float>(model.totals().length) + editor::consist_unread_length) && model.totals().unread == 1,
          "the length the model reads and the stand-in's make the scene's");
    check(scene.cars[0].engine && scene.cars[0].read && scene.cars[0].model && !scene.cars[0].flipped && scene.cars[0].folder == "loco" && scene.cars[0].name == "vl",
          "the locomotive: read, with its model, not turned, named as the game reads it (lower case)");
    check(scene.cars[1].flipped && scene.cars[1].read && scene.cars[1].model, "the turned car is turned");
    check(!scene.cars[2].read && !scene.cars[2].model, "the car whose file is not there: not read, no model");
    check(scene.cars[3].read && !scene.cars[3].model, "the car whose shape is not there: read, no model");
    // What the consist fastens to a car.
    check(scene.cars[1].freight.size() == 1 && scene.cars[1].freight[0].shape == "load.s" && near(scene.cars[1].freight[0].position[1], 1.25f) &&
              near(scene.cars[1].freight[0].position[2], -2.0f),
          "the consist's object on the car, at its place");
    check(scene.cars[1].remove_own && scene.cars[1].removes == "own.s" && !scene.cars[0].remove_own && scene.cars[0].freight.empty(),
          "the car file's own object taken off by the consist");

    // What stands under a place, where a dragged car lands.
    check(!scene.car_at(-0.1f) && !scene.car_at(scene.length) && !scene.car_at(1e6f), "nothing past the train's ends");
    check(scene.car_at(0.0f) == std::size_t{0} && scene.car_at(31.99f) == std::size_t{0} && scene.car_at(32.0f) == std::size_t{1} &&
              scene.car_at(46.6f) == std::size_t{2} && scene.car_at(scene.length - 0.01f) == std::size_t{3},
          "the car at a place");
    check(scene.joint_at(-5.0f) == 0 && scene.joint_at(15.9f) == 0 && scene.joint_at(16.1f) == 1 && scene.joint_at(39.0f) == 1 && scene.joint_at(39.5f) == 2 &&
              scene.joint_at(scene.length + 3.0f) == 4,
          "a car lands at the joint nearest to where it is let go");
    check(near(scene.joint_place(0), 0.0f) && near(scene.joint_place(1), 32.0f) && near(scene.joint_place(4), scene.length) && near(scene.joint_place(9), scene.length),
          "the joints' places");

    // An edit: the scene follows the consist.
    check(model.move(0, 3).empty() && model.flip(3).empty(), "the locomotive moved to the tail and turned");
    scene = editor::consist_scene(model.document(), model.infos(), model.revision());
    check(scene.cars.size() == 4 && scene.cars[3].name == "vl" && scene.cars[3].flipped && near(scene.cars[3].rear, scene.length) &&
              near(scene.cars[3].front, scene.length - 32.0f) && near(scene.cars[0].length, 14.5f) && near(scene.cars[0].front, 0.0f) && scene.cars[0].flipped,
          "after the edit: the locomotive last and turned, the box car first");
    check(scene.cars[0].freight.size() == 1, "the car's object moved with it");
    check(undo.undo() && undo.undo(), "both steps undone");
    scene = editor::consist_scene(model.document(), model.infos(), model.revision());
    check(scene.cars[0].name == "vl" && !scene.cars[0].flipped && near(scene.cars[1].front, 32.0f), "undone: as it was");

    // The side picture's window.
    const float margin = editor::consist_strip_margin;
    const float fit = editor::consist_strip_fit(scene, 1000.0f);
    check(near(fit, 1000.0f / (scene.length + 2.0f * margin)), "the whole train's scale: " + std::to_string(fit));
    auto strip = editor::consist_strip_kept(scene, {.width = 1000.0f, .scale = fit, .start = 123.0f});
    check(near(strip.start, -margin) && near(strip.x_of(0.0f), margin * fit) && near(strip.x_of(scene.length), 1000.0f - margin * fit),
          "the whole train in the window, room at both ends");
    check(near(strip.metres_at(strip.x_of(40.0f)), 40.0f), "a place and its pixel");
    // A short train in a wide window stands in the middle.
    const auto wide = editor::consist_strip_kept(scene, {.width = 4000.0f, .scale = 20.0f, .start = 0.0f});
    check(near(0.5f * (wide.x_of(0.0f) + wide.x_of(scene.length)), 2000.0f), "a train shorter than the window stands in its middle");
    // Zoomed in about a pixel: what was under it stays there.
    const float under = strip.metres_at(700.0f);
    const auto zoomed = editor::consist_strip_zoomed(scene, strip, 3.0f, 700.0f);
    check(near(zoomed.scale, fit * 3.0f) && near(zoomed.metres_at(700.0f), under), "zoomed about the pointer");
    // No further out than the whole train, no further in than the limit.
    check(near(editor::consist_strip_zoomed(scene, strip, 0.01f, 500.0f).scale, fit), "zoomed out: no further than the whole train");
    check(near(editor::consist_strip_zoomed(scene, strip, 1e6f, 500.0f).scale, strip.most), "zoomed in: no further than the limit");
    auto low = strip;
    low.most = 20.0f;
    check(near(editor::consist_strip_zoomed(scene, low, 1e6f, 500.0f).scale, 20.0f), "zoomed in: the picture's own limit");
    // Kept on the train when moved past its ends.
    auto moved = zoomed;
    moved.start = 1e6f;
    moved = editor::consist_strip_kept(scene, moved);
    check(near(moved.metres_at(moved.width), scene.length + margin), "moved past the tail: the tail and its room at the right edge");
    moved.start = -1e6f;
    moved = editor::consist_strip_kept(scene, moved);
    check(near(moved.start, -margin), "moved past the head: the head and its room at the left edge");
    // A car brought into the window.
    auto showing = editor::consist_strip_showing(scene, moved, 3);
    check(showing.x_of(scene.cars[3].front) >= -0.5f && showing.x_of(scene.cars[3].rear) <= showing.width + 0.5f, "the last car brought into the window");
    showing = editor::consist_strip_showing(scene, showing, 0);
    check(showing.x_of(scene.cars[0].front) >= -0.5f, "the first car brought back");
    // An empty train: a window all the same.
    const editor::ConsistScene none;
    check(editor::consist_strip_fit(none, 800.0f) > 0.0f && !none.car_at(0.0f) && none.joint_at(3.0f) == 0 && near(none.joint_place(0), 0.0f),
          "an empty train has a window and no cars");

    // The cars' files change under the open consist: one put where there
    // was none, another length in one, a model put beside its car. The
    // files are published anew, the consist is as it was (its revision
    // too): the key is another one, and the scene made by it has what the
    // files say now.
    {
        scene = editor::consist_scene(model.document(), model.infos(), model.revision());
        const auto revision = model.revision();
        const auto generation = vfs.generation();
        write(set / "Wag" / "gone.wag", wagon("Freight", "box.s", 9.0));
        write(set / "Wag" / "box.wag", wagon("Freight", "box.s", 25.0));
        write(set / "Wag" / "nowhere.s", "shape");
        vfs.rescan_all();
        check(vfs.generation() != generation && model.revision() == revision, "the files published anew, the consist as it was");
        const auto key = editor::consist_scene_key(model.infos(), model.revision());
        check(key != scene.key, "a car's file changed: another key at the same revision");
        const auto now = editor::consist_scene(model.document(), model.infos(), model.revision());
        check(now.key == key && now.revision == revision, "the scene made again carries the new key");
        check(now.cars[2].read && now.cars[2].model && near(now.cars[2].length, 9.0f), "the car whose file was put there: read, with its length");
        check(near(now.cars[1].length, 25.0f) && near(now.cars[2].front, 32.0f + 25.0f), "the car whose length changed: its own, the next one's place with it");
        check(now.cars[3].read && now.cars[3].model, "the car whose model was put there: with its model");
        // Published anew with nothing changed (the watcher's look round): the same key, nothing to make again.
        const auto again = vfs.generation();
        vfs.rescan_all();
        check(editor::consist_scene_key(model.infos(), model.revision()) == key, "the files looked at again, none changed: the same key");
        std::cout << "generations: " << generation << " -> " << again << " -> " << vfs.generation() << '\n';

        // A length out of all measure in a file (and none at all): the
        // car is no longer than the longest, the train has an end.
        write(set / "Wag" / "gone.wag", wagon("Freight", "box.s", 9000000000.0));
        write(set / "Wag" / "box.wag", wagon("Freight", "box.s", 1e30));
        vfs.rescan_all();
        const auto far = editor::consist_scene(model.document(), model.infos(), model.revision());
        check(far.key != key && near(far.cars[2].length, editor::consist_longest_car) && near(far.cars[1].length, editor::consist_longest_car),
              "a car said to be longer than any is as long as the longest: " + std::to_string(far.cars[2].length) + " m, " + std::to_string(far.cars[1].length) + " m");
        check(std::isfinite(far.length) && far.length <= 4.0f * editor::consist_longest_car, "and the train has an end: " + std::to_string(far.length) + " m");
    }

    std::filesystem::remove_all(root, error);
    if (failures == 0) std::cout << "consist_scene_test: ok\n";
    return failures == 0 ? 0 : 1;
}
