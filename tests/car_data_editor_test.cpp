// The consist editor's data of a car (docs/consist-editor.md, stage 3): a
// car's fields read by the description, changed, taken back and kept in a
// project's companion; the rest of the companion stays to the letter; the
// steps of the undo; where a value comes from; what is refused; nothing is
// written into the game's files. With an installation: every .wag and .eng
// of it read, on each a value set and taken back.

#include "test_temp.hpp"

#include <openrts/core/core.hpp>
#include <openrts/core/installation.hpp>
#include <openrts/core/vfs.hpp>
#include <openrts/editor/car_data.hpp>
#include <openrts/editor/undo.hpp>
#include <openrts/formats/car_companion.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/ui/text.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <share.h>
#endif

namespace {

namespace editor = openrts::editor;
namespace formats = openrts::formats;
namespace json5 = openrts::core::json5;
namespace fs = std::filesystem;

int failures = 0;

void check(const bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAIL: " << what << '\n';
        ++failures;
    }
}

void write(const fs::path& file, const std::string& text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

[[nodiscard]] std::string read(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

// Every file under a folder with its bytes.
[[nodiscard]] std::map<std::string, std::string> tree(const fs::path& root) {
    std::map<std::string, std::string> out;
    std::error_code error;
    for (const auto& entry : fs::recursive_directory_iterator(root, error))
        if (entry.is_regular_file()) out[openrts::core::path_text(entry.path())] = read(entry.path());
    return out;
}

[[nodiscard]] json5::Value number(const double value) {
    json5::Value out;
    out.kind = json5::Kind::number;
    out.number = value;
    return out;
}
[[nodiscard]] json5::Value text(const std::string& value) {
    json5::Value out;
    out.kind = json5::Kind::string;
    out.string = value;
    return out;
}
[[nodiscard]] json5::Value flag(const bool value) {
    json5::Value out;
    out.kind = json5::Kind::boolean;
    out.boolean = value;
    return out;
}

[[nodiscard]] std::string utf16(const std::string& ascii) {
    std::string out = "\xFF\xFE";
    for (const char c : ascii) {
        out.push_back(c);
        out.push_back('\0');
    }
    return out;
}

// A locomotive that says everything a companion can keep.
const std::string loco = R"(SIMISA@@@@@@@@@@JINX0D0t______

Wagon ( loco
	comment ( a car of the test )
	Type ( Engine )
	WagonShape ( loco.s )
	FreightAnim ( cargo.s 1 1 )
	Size ( 3.2m 5.0m 32.0m )
	Mass ( "184.5t" )
	WheelRadius ( 0.625m )
	NumWheels ( 8 )
	PantographRaiseTime ( 4 )
	PassengerCapacity ( 2 )
	ORTSDraftGear ( "SH-1-TM" )
	Coupling (
		Type ( Automatic )
		Spring (
			Stiffness ( 1e6N/m 2e6N/m )
			Damping ( 3e6N/m/s 4e6N/m/s )
			Break ( 5e6N 6e6N )
			r0 ( 10cm 20cm )
		)
		CouplingHasRigidConnection ( )
		Velocity ( 0.01m/s )
	)
	Coupling (
		Type ( Bar )
		Spring (
			Stiffness ( 1.5e6N/m 2.5e6N/m )
			Damping ( 3.5e6N/m/s 4.5e6N/m/s )
			Break ( 5.5e6N 6.5e6N )
			r0 ( 11cm 21cm )
		)
		Velocity ( 0.02m/s )
	)
	Friction ( 100N/m/s 1 5mph 2N/m/s 1.5 )
	Adheasion ( 0.2 0.4 2 0.1 )
	DerailRailHeight ( 4cm )
	DerailRailForce ( 2.5m/s^2*32.5t )
	DerailBufferForce ( 400kN )
	FrameSpringStiffness ( 5500000 )
	FrameSpringDamping ( 230000 )
	Sound ( loco.sms )
	Interior ( InteriorFile ( salon.s 1 ) SoundInt ( salon.sms ) )
	SMECable ( 1 1 )
	HVBus ( 1 0 )
	BrakeEquipmentType ( "Triple_valve, Auxilary_reservoir, EP_brake, Handbrake" )
	BrakeSystemType ( "Air_single_pipe, EP" )
	MaxHandbrakeForce ( 60kN )
	MaxBrakeForce ( 480kN )
	TripleValveRatio ( 2.5 )
	MaxReleaseRate ( 14.7 )
	MaxApplicationRate ( 14.7 )
	MaxAuxilaryChargingRate ( 21 )
	BrakeCylinderPressureForMaxBrakeBrakeForce ( 58 )
	TrainPipeLeakRate ( 0.05 )
	ORTSBrakeShoeType ( "cast_iron" )
	ORTSBrakeForce ( 300kN )
	ORTSBrakeDistributor ( "292" )
	ORTSBrakeSensor418 ( 1 )
	WagonEmptyWeight ( 180t )
	FreightWeightWhenFull ( 6t )
	Lights ( 2 Light ( Type ( 1 ) States ( 1 State ( LightColour ( ffffffff ) ) ) ) Light ( Type ( 0 ) ) )
)

Engine ( loco
	Wagon ( loco )
	Type ( Electric )
	CabView ( cab.cvf )
	MaxPower ( 6250kW )
	MaxForce ( 450kN )
	MaxContinuousForce ( 380kN )
	MaxVelocity ( 110km/h )
	MaxCurrent ( 800A )
	Sanding ( 20mph )
	MaxSandingTime ( 600s )
	MaxDieselLevel ( 5000L )
	AirBrakesMainResVolume ( 48.39ft^3 )
	AirBrakesMainMaxAirPressure ( 130 )
	AirBrakesCompressorRestartPressure ( 110 )
	ORTSCompressorCapacity ( 3.5 )
	DynamicBrakesMaximumForce ( 330kN )
	Sound ( cab.sms )
	EngineControllers (
		Throttle ( 0 1 0.1 0 NumNotches ( 3 Notch ( 0 0 Dummy ) Notch ( 0.5 0 Dummy ) Notch ( 1 0 Dummy ) ) )
		Brake_Train ( 0 1 0.1 0 NumNotches ( 5 ) )
	)
	Name ( "Test loco" )
)

EngExtended (
	LocomotiveSeries ( "vl80" )
	NumEngines ( 4 EngineAxles ( 1 2 ) EngineAxles ( 3 4 ) )
	NumAxles ( 8 )
	MaxNumSlaveLoco ( 2 )
	SMECable ( 1 0 )
	HVBus ( 0 1 )
	ExcludePantograph ( 1 )
	AlwaysUsePanto ( 1 )
	LowerPantoOnStop ( 1 )
	RaiseSecondPantoWhenSpeedBelow ( 5km/h )
	MaxLineCurrentVelocityIncrease ( 0.5 100 )
	WorksOnLineVoltages ( 2 LineVoltage ( 19000 29000 45 55 ) LineVoltage ( 2700 4000 0 0 ) )
	MaxLineCurrent ( 700 )
	MaxLineCurrentCatenaryBurnTime ( 30 )
)
)";

// A plain wagon as most of the content's are: little said, a scale over its brakes.
const std::string box = R"(Wagon ( box
	Type ( Freight ) WagonShape ( box.s ) Size ( 3m 4m 14.7m ) Mass ( 22t ) NumWheels ( 4 )
	Coupling ( Type ( Automatic ) Spring ( Stiffness ( 0 0 ) Break ( 1e6 2e6 ) ) )
	Friction ( 0 0 0 0 0 )
	BrakeEquipmentType ( "Triple_valve, Auxilary_reservoir" ) BrakeSystemType ( "Air_single_pipe" )
	MaxBrakeForce ( 100kN ) TripleValveRatio ( 2.5 ) MaxReleaseRate ( 10 ) MaxApplicationRate ( 20 )
	Sound ( box.sms )
)
)";
const std::string box_rts = "Wagon ( RTSMaxReleaseRate ( 12 ) AddBrakeForce ( 10kN ) ScaleBrakeForce ( 1.5 ) )\r\n";

// A mod's companion of a car, with what the editor does not know in it.
const std::string gon_companion = "# kept by hand\r\nWagon (\r\n\tcomment ( the lamps are the inspector's )\r\n\tMass ( 21.5t )\r\n\tMystery ( 1 \"two\" ( three ) )\r\n)\r\n";

const std::string rule = R"(
function car(c)
    if c.engine_type == "electric" then
        c.compressor_on = 7.5
        c.compressor_off = 9.0
    end
end
)";

const editor::StockItem the_loco{.folder = "Loco", .name = "loco", .engine = true}, the_box{.folder = "Wag", .name = "box"}, the_gon{.folder = "Wag", .name = "gon"},
    bare{.folder = "Loco", .name = "bare", .engine = true};

// Another value a field may have (none: it has no other).
[[nodiscard]] std::vector<json5::Value> others(const editor::CarDataField& field, const json5::Value& now) {
    using openrts::reflect::Kind;
    std::vector<json5::Value> out;
    switch (field.type->kind) {
    case Kind::boolean:
        if (now.is_null()) out = {flag(true), flag(false)};
        else out = {flag(!now.boolean)};
        break;
    case Kind::integer: {
        // Its own bits or numbers: up and down.
        for (const double step : {1.0, -1.0, 2.0, 4.0})
            if (now.number + step >= 0.0) out.push_back(number(now.number + step));
        break;
    }
    case Kind::real: out = {number(static_cast<float>(now.number * 1.25 + 1.0)), number(static_cast<float>(now.number * 0.5 + 0.125))}; break;
    case Kind::text:
    case Kind::asset: out = {text(now.string == "other file.s" ? "another.s" : "other file.s")}; break;
    case Kind::choice:
        for (const auto& [value, name] : field.type->choices)
            if (name != now.string) out.push_back(text(name));
        break;
    default: break;
    }
    return out;
}

// What the game itself takes from another field where the file says nothing.
[[nodiscard]] bool follows(const std::string& path, const std::string& set) {
    if (set == "mass") return path.starts_with("couplings.") || path.starts_with("frame_spring_") || path == "draft_gear" || path == "brakes.distributor";
    // The stock rules see the car's kind, its mass and its ЭПТ.
    const bool ruled = path == "brakes.distributor" || path == "draft_gear" || path == "engine.main_reservoir_max" || path == "engine.compressor_restart" || path == "engine.compressor_capacity";
    if (set == "brakes.equipment") return ruled || path == "brakes.max_handbrake_force";
    if (set == "kind") return ruled || path == "passenger_capacity";
    if (set == "engine.kind" || set == "brakes.system") return ruled;
    return false;
}

[[nodiscard]] std::map<std::string, std::string> values(editor::CarDataModel& model, const editor::StockItem& item) {
    std::map<std::string, std::string> out;
    for (const auto& field : model.fields(item))
        if (const auto value = model.value(item, field.path)) out[field.path] = openrts::core::fold_case(json5::write(value->now));
    return out;
}

// Every field of a car set to another value and taken back; the companion
// before and after the same to the letter.
void each_field(editor::CarDataModel& model, const editor::StockItem& item, const std::set<std::string>& refused, const std::string& what) {
    const editor::StockItem items[] = {item};
    const auto was = values(model, item);
    const auto companions = model.companions();
    const auto fields = model.fields(item); // a copy: the model may read the car again
    std::size_t set = 0;
    for (const auto& field : fields) {
        if (!field.kept) continue;
        const auto now = model.value(item, field.path);
        check(now.has_value(), what + ": " + field.path + " is read");
        if (!now) continue;
        std::string error = "no other value";
        std::optional<json5::Value> wanted;
        for (const auto& other : others(field, now->now)) {
            error = model.set(items, field.path, other);
            if (!error.empty()) continue;
            wanted = other;
            break;
        }
        if (refused.contains(field.path)) {
            check(!wanted, what + ": " + field.path + " is refused");
            check(values(model, item) == was && model.companions() == companions, what + ": " + field.path + " refused changes nothing");
            continue;
        }
        check(wanted.has_value(), what + ": " + field.path + " is set: " + error);
        if (!wanted) continue;
        ++set;
        const auto after = model.value(item, field.path);
        const auto written = wanted->is_number() ? std::abs(after->now.number - wanted->number) <= std::abs(wanted->number) * 1e-6
                                                 : openrts::core::fold_case(json5::write(after->now)) == openrts::core::fold_case(json5::write(*wanted));
        check(written, what + ": " + field.path + " = " + json5::write(*wanted) + ", read " + json5::write(after->now));
        check(after->changed && after->from == editor::CarDataFrom::project && json5::write(after->file) == json5::write(now->file), what + ": " + field.path + " is marked as the project's");
        for (const auto& [path, value] : values(model, item))
            if (path != field.path && value != was.at(path) && !follows(path, field.path))
                check(false, what + ": " + field.path + " set, and " + path + " went from " + was.at(path) + " to " + value);
        error = model.reset(items, {field.path});
        check(error.empty() && values(model, item) == was, what + ": " + field.path + " taken back: " + error);
        if (model.companions() != companions) {
            std::cerr << "--- before\n" << (companions.empty() ? "" : companions.begin()->second) << "\n--- after\n" << (model.companions().empty() ? "" : model.companions().begin()->second) << "\n---\n";
            check(false, what + ": " + field.path + " set and taken back: the companion is another");
        }
    }
    std::cout << what << ": " << set << " fields set and taken back\n";
}

// Companions of the locomotive written in one way or another.
struct Writing {
    const char* name;
    std::string bytes;
};
[[nodiscard]] std::vector<Writing> writings_of_loco() {
    return {
        {"nothing", ""},
        {"one line", "Wagon ( Mystery ( 1 ) )"},
        {"one line with its end", "Wagon ( Mystery ( 1 ) )\n"},
        {"lines of LF", "Wagon (\n  Mystery ( 1 )\n)\n"},
        {"lines of CRLF, no last one", "Wagon (\r\n\tMystery ( 1 )\r\n)"},
        {"a comment at the end of the block", "Wagon (\r\n\tMystery ( 1 )\r\n\tcomment ( last )\r\n)\r\n"},
        {"only a comment", "comment ( nothing yet )\r\n"},
        {"an empty block", "Wagon ( )\r\n"},
        {"an empty block in lines", "Wagon (\r\n)\r\n"},
        {"a section after another", "Engine (\r\n\tMystery ( 1 )\r\n)\r\n\r\nWagon (\r\n\tMystery ( 2 )\r\n)\r\n"},
        {"two bytes a letter", utf16("Wagon (\r\n\tMystery ( 1 )\r\n)\r\n")},
        {"a value of its own", "Wagon (\r\n\tMass ( 100t ) # weighed\r\n)\r\n"},
        {"in the lamps' own blocks", "Wagon (\r\n\tLights ( 1\r\n\t\tLight ( Type ( 0 ) )\r\n\t)\r\n\tRTSLights ( )\r\n)\r\n"},
    };
}

// A value set and taken back leaves the bytes as they were.
void writings() {
    const auto source = formats::CarSource::of(loco);
    check(source.read(), "the locomotive's text is read");
    const std::vector<std::pair<std::string, formats::CarValue>> sets = {
        {"mass", 61500.0},
        {"length", 15.5},
        {"couplings.2.break_tension", 750000.0},
        {"couplings.1.rigid", false},
        {"brakes.max_brake_force", 123000.0},
        {"brakes.distributor", std::string("483")},
        {"engine.max_power", 3000000.0},
        {"engine.kind", std::string("diesel")},
        {"engine.series", std::string("chs7")},
        {"engine.line_voltages.2.max_voltage", 3900.0},
        {"sound", std::string("other.sms")},
        {"interior_sound", std::string("other.sms")},
        {"shape", std::string("other.s")},
        {"brakes.max_release_rate", 0.5},
    };
    for (const auto& way : writings_of_loco()) {
        std::string error;
        const auto companion = formats::CarCompanion::parse(way.bytes, error);
        check(companion.has_value(), std::string("a companion of ") + way.name + ": " + error);
        if (!companion) continue;
        check(companion->bytes() == way.bytes, std::string(way.name) + ": its bytes as they were");
        for (const auto& [path, value] : sets) {
            if (path == "mass" && companion->says("mass")) continue; // that one is another's
            auto edited = *companion;
            check(edited.set(source, path, value) && edited.says(path) && edited.changes(source, path), std::string(way.name) + ": " + path + " is written");
            check(edited.text().find("Mystery") != std::string::npos || companion->text().find("Mystery") == std::string::npos, std::string(way.name) + ": what is not known stays");
            const auto in_it = edited.text();
            edited.reset(source, path);
            if (!(edited == *companion) && !edited.same_words(*companion))
                std::cerr << "--- set\n" << in_it << "\n--- taken back\n" << edited.text() << "\n---\n";
            check(edited.same_words(*companion), std::string(way.name) + ": " + path + " taken back: the words as they were");
            // An empty Wagon ( ) goes with what was put in it: putting the
            // text back as it was is the model's (project_writings).
            if (!std::string_view(way.name).starts_with("an empty block"))
                check(edited.bytes() == way.bytes, std::string(way.name) + ": " + path + " taken back: the bytes as they were");
        }
    }
    // The content's companion, which a project's one is read in place of:
    // begun as its copy, a value taken back leaves the copy; begun without
    // its words, they come back with the value.
    const Writing contents[] = {
        {"a mass", "Wagon (\r\n\tMass ( 100t ) # weighed\r\n\tMystery ( 1 )\r\n)\r\n"},
        {"a mass as the file has it", "Wagon (\r\n\tMass ( 184.5t )\r\n)\r\n"},
        {"one coupler", "Wagon (\r\n\tCoupling ( Type ( Chain ) Spring ( Break ( 1e6N 2e6N ) ) )\r\n)\r\n"},
        {"both couplers", "Wagon (\r\n\tCoupling ( Type ( Chain ) )\r\n\tCoupling ( Type ( Bar ) CouplingHasRigidConnection ( ) )\r\n)\r\n"},
        {"the older words", "Wagon (\r\n\tWagonShape ( theirs.s )\r\n\tSound ( theirs.sms )\r\n)\r\n"},
        {"what is read over the brakes", "Wagon (\r\n\tAddBrakeForce ( 10kN )\r\n\tScaleBrakeForce ( 1.5 )\r\n\tRTSMaxReleaseRate ( 12 )\r\n)\r\n"},
        {"sizes", "Wagon (\r\n\tSize ( 3m 4m 20m )\r\n)\r\nEngine (\r\n\tMaxPower ( 100kW )\r\n)\r\n"},
    };
    for (const auto& content : contents) {
        const auto with = formats::CarSource::of(loco, {}, content.bytes);
        std::string error;
        const auto companion = formats::CarCompanion::parse(content.bytes, error);
        const std::string name = std::string("over a mod's companion with ") + content.name + ": ";
        check(companion.has_value() && with.companion() == content.bytes, name + error);
        if (!companion) continue;
        for (const auto& [path, given] : sets) {
            // Neither of their couplers in front is without play: this one is to be.
            const auto value = path == "couplings.1.rigid" && content.bytes.find("Coupling") != std::string::npos ? formats::CarValue(true) : given;
            check(!companion->changes(with, path), name + path + ": its copy changes nothing");
            auto edited = *companion;
            check(edited.set(with, path, value) && edited.changes(with, path), name + path + " is written");
            const auto in_it = edited.text();
            edited.reset(with, path);
            if (edited.bytes() != content.bytes) std::cerr << "--- set\n" << in_it << "\n--- taken back\n" << edited.text() << "\n---\n";
            check(edited.bytes() == content.bytes, name + path + " taken back: the bytes as they were");
            formats::CarCompanion fresh;
            check(fresh.set(with, path, value) && fresh.changes(with, path), name + path + " is written in a new one");
            fresh.reset(with, path);
            check(!fresh.changes(with, path), name + path + " taken back in a new one: as the files say: " + fresh.text());
        }
    }
    // Two of a block's values: the block stays till both are taken back.
    formats::CarCompanion two;
    check(two.set(source, "width", 3.5) && two.set(source, "length", 30.0), "two sides set");
    check(two.text() == "Wagon (\r\n\tSize ( 3.5m 5.0m 30m )\r\n)\r\n", "one block of them, the third as the file has it: " + two.text());
    two.reset(source, "width");
    check(two.text() == "Wagon (\r\n\tSize ( 3.2m 5.0m 30m )\r\n)\r\n" && !two.changes(source, "width") && two.changes(source, "length"), "one taken back: " + two.text());
    two.reset(source, "length");
    check(two.text().empty() && two.empty(), "both taken back: nothing left: " + two.text());
    check(!formats::CarCompanion::keeps("name") && !formats::CarCompanion::keeps("lights.1.kind") && !formats::CarCompanion::keeps("couplings.3.type") &&
              !formats::CarCompanion::keeps("mass.1") && !formats::CarCompanion::keeps("") && !formats::CarCompanion::keeps("engine.cab_view"),
          "what a companion does not keep");
    check(formats::CarCompanion::together("width", "length") && formats::CarCompanion::together("couplings.1.type", "couplings.2.velocity") &&
              formats::CarCompanion::together("engine.main_reservoir_max", "engine.compressor_restart") && !formats::CarCompanion::together("mass", "length"),
          "what is said together");
}

// The same through the model, each writing the project's own file: a value
// set and taken back leaves it to the letter, an empty Wagon ( ) too.
void project_writings(const openrts::core::Vfs& vfs, const fs::path& root) {
    const std::vector<std::pair<std::string, json5::Value>> sets = {
        {"mass", number(61500.0)},
        {"length", number(15.5)},
        {"couplings.1.rigid", flag(false)},
        {"couplings.2.break_tension", number(750000.0)},
        {"brakes.max_brake_force", number(123000.0)},
        {"brakes.distributor", text("483")},
        {"engine.main_reservoir_max", number(8.0)},
        {"engine.compressor_restart", number(6.0)},
        {"engine.series", text("chs7")},
        {"interior_sound", text("other.sms")},
    };
    const editor::StockItem items[] = {the_loco};
    std::size_t nth = 0;
    for (const auto& way : writings_of_loco()) {
        const auto project = root / ("writing" + std::to_string(++nth));
        const auto file = project / "Trains" / "TRAINSET" / "Loco" / "loco.eng.openrts";
        if (!way.bytes.empty()) write(file, way.bytes);
        editor::CarDataModel model;
        model.set_vfs(&vfs);
        model.set_project(project);
        const std::string name = std::string("the project's own, ") + way.name + ": ";
        for (const auto& [path, value] : sets) {
            if (model.value(the_loco, path)->changed) continue; // the file's own mass: taken back it is the car's
            const auto was = values(model, the_loco);
            const auto why = model.set(items, path, value);
            check(why.empty() && model.unsaved(), name + path + " is set: " + why);
            check(model.reset(items, {path}).empty() && !model.unsaved() && values(model, the_loco) == was, name + path + " taken back");
        }
        // All of them at once, then as in the files; what the file said by itself goes with it.
        for (const auto& [path, value] : sets) (void)model.set(items, path, value);
        check(model.save().empty() && !model.unsaved() && read(file) != way.bytes, name + "saved with all of them");
        for (const auto& [path, value] : sets) check(model.reset(items, {path}).empty(), name + path + " taken back after the save");
        check(model.save().empty() && (way.bytes.empty() ? !fs::exists(file) : true), name + "saved again");
        check(model.reset(items).empty() && model.changed(the_loco).empty(), name + "nothing is changed any more");
        editor::CarDataModel plain;
        plain.set_vfs(&vfs);
        auto now = values(model, the_loco), files = values(plain, the_loco);
        now.erase("lights"), files.erase("lights"); // the project's own lamps are not this editor's
        check(now == files, name + "all as in the files");
    }
}

// What stands in a car by its data (its second model, its lamps) moved: one
// step, only its own numbers in the companion, all taken back to the letter.
void standings(const fs::path& root) {
    const auto game = root / "standing", project = root / "standing_project";
    const auto folder = game / "TRAINS" / "TRAINSET" / "Lamp";
    const std::string car = R"(Wagon ( lamp Type ( Engine ) WagonShape ( s.s ) FreightAnim ( deco.s 1 1 ) Size ( 3m 4m 16m ) Mass ( 92t ) WheelRadius ( 0.625m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 )
	Lights ( 3
		Light ( LightID ( 0 ) Type ( 0 ) Conditions ( Headlight ( 2 ) ) LightTexture ( glow.ace ) States ( 2
			State ( 1 LightColour ( ffffeedd ) Position ( 0.7 1.5 8.1 ) Radius ( 0.2 ) )
			State ( 0.5 LightColour ( ff102030 ) Position ( 0.8 1.5 8.1 ) Azimuth ( 0 10 0 ) Radius ( 0.3 ) ) ) )
		Light ( LightID ( 1 ) Type ( 1 ) Conditions ( Headlight ( 3 ) Unit ( 3 ) ) States ( 1 State ( 1 LightColour ( ffffffff ) Position ( 0.4 3.5123456 8 ) Azimuth ( 0 0 0 ) Elevation ( 2.123456 0 0 ) Radius ( 500 ) Angle ( 12 ) ) ) )
		Light ( LightID ( 2 ) Type ( 1 ) States ( 1 State ( 1 LightColour ( ffffffff ) Position ( 0 3.5 8 ) Radius ( 500 ) Angle ( 12 ) ) ) )
	)
)
Engine ( lamp Wagon ( lamp ) Type ( Electric ) MaxPower ( 3200kW ) MaxForce ( 230kN ) MaxVelocity ( 110km/h ) )
)";
    write(folder / "lamp.eng", car);
    // Another whose lamps a mod's companion has, kept by hand.
    write(folder / "own.eng", car);
    const std::string by_hand = "Wagon (\r\n\tLights ( 2 # by hand\r\n\t\tLight ( LightID ( 1 ) Type ( 0 ) States ( 1 State ( 1 LightColour ( ff00ff00 ) Azimuth ( 0 5 0 ) Position ( 1.0 2.50 3 ) Radius ( 0.2 ) ) ) )\r\n"
                                "\t\tLight ( LightID ( 0 ) Type ( 0 ) comment ( the left one ) States ( 1 State ( 1 LightColour ( ff00ff00 ) Radius ( 0.2 ) Position ( -1.0 2.50 3 ) ) ) )\r\n\t)\r\n)\r\n";
    write(folder / "own.eng.openrts", by_hand);
    write(folder / "plain.wag", "Wagon ( plain Type ( Freight ) WagonShape ( s.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) )");
    fs::create_directories(project);
    const auto was = tree(game);
    openrts::core::Vfs vfs;
    vfs.mount_directory(game);
    vfs.build_index();
    editor::UndoStack undo;
    editor::CarDataModel model;
    model.set_undo(&undo);
    model.set_vfs(&vfs);
    const editor::StockItem lamp{.folder = "Lamp", .name = "lamp", .engine = true}, own{.folder = "Lamp", .name = "own", .engine = true}, plain{.folder = "Lamp", .name = "plain"}, one[] = {lamp};
    using Place = formats::CarPlace;
    const auto close = [](const Place& a, const Place& b) {
        return std::abs(a.x - b.x) < 1e-4f && std::abs(a.y - b.y) < 1e-4f && std::abs(a.z - b.z) < 1e-4f && std::abs(formats::whole_turn(a.yaw - b.yaw)) < 1e-3f && std::abs(a.pitch - b.pitch) < 1e-3f &&
               std::abs(a.roll - b.roll) < 1e-3f;
    };
    const auto at = [&](const editor::StockItem& item, const char* key) {
        const auto stands = model.standing(item, key);
        check(stands.has_value(), std::string(key) + " stands somewhere");
        return stands ? stands->now : Place{};
    };
    check(!model.stand(lamp, "load", {.x = 1.0f}, "Load").empty() && model.companions().empty(), "no project: only shown");
    // The word itself: what is left out is 0; a place as a matrix and back.
    const auto said = [&](const std::string& words) { return formats::load_wagon(vfs, "Lamp", "plain", false, {}, "Wagon ( " + words + " )").freight_place; };
    check(said("ORTSFreightAnimPlace ( 0.5 -1.25 )") == Place{.x = 0.5f, .y = -1.25f} && said("ORTSFreightAnimPlace ( )").none() && said("Mass ( 22t )").none() &&
              said("ORTSFreightAnimPlace ( 1 2 3 90 -5 2.5 )") == Place{1.0f, 2.0f, 3.0f, 90.0f, -5.0f, 2.5f},
          "the word for its place is read");
    for (const float yaw : {-170.0f, -90.0f, 0.0f, 35.0f, 180.0f})
        for (const float pitch : {-80.0f, 0.0f, 12.0f})
            for (const float roll : {-100.0f, 0.0f, 45.0f}) {
                const Place place{1.0f, -2.0f, 3.0f, yaw, pitch, roll};
                const auto matrix = formats::place_matrix(place);
                check(close(formats::place_of(matrix), place), "a place as a matrix and back: " + std::to_string(yaw) + " " + std::to_string(pitch) + " " + std::to_string(roll));
            }
    // Turned to its right, its front is to the right (+x); dipped, down.
    const auto right = formats::place_matrix({.yaw = 90.0f}), dipped = formats::place_matrix({.pitch = 30.0f});
    check(std::abs(right[8] - 1.0f) < 1e-5f && std::abs(right[10]) < 1e-5f && std::abs(dipped[9] + 0.5f) < 1e-5f, "which way the turns go");
    model.set_project(project);
    check(at(lamp, "load").none() && model.standing(lamp, "load")->leans && !model.standing(lamp, "load")->changed, "the second model where the car's own is");
    check(at(lamp, "lamp:0") == Place{.x = 0.7f, .y = 1.5f, .z = 8.1f} && !model.standing(lamp, "lamp:0")->leans, "a glow by its first state");
    check(close(at(lamp, "lamp:1"), {-0.4f, 3.5123456f, -8.0f, 180.0f, 2.123456f, 0.0f}), "a beam of the last car, at its other end");
    check(!model.standing(lamp, "lamp:3") && !model.standing(lamp, "lamp:") && !model.standing(lamp, "body") && !model.standing(plain, "load") && !model.standing(plain, "lamp:0"), "what the car's data do not place");
    check(!model.stand(lamp, "body", {.x = 1.0f}, "Body").empty() && undo.size() == 0, "and it is not moved");

    // The second model: its block alone.
    check(model.stand(lamp, "load", {0.5f, -0.25f, 1.2345678f, 390.0f, 0.0f, 5.0f}, "Load").empty() && undo.size() == 1 && undo.undo_name() == "Moved: Load", "moved in one step: " + undo.undo_name());
    check(at(lamp, "load") == Place{0.5f, -0.25f, 1.235f, 30.0f, 0.0f, 5.0f} && model.standing(lamp, "load")->changed && model.standing(lamp, "load")->file.none(), "to the millimetre, a turn within half a circle");
    check(!model.companions().empty() && model.companions().begin()->second == "Wagon (\r\n\tORTSFreightAnimPlace ( 0.5 -0.25 1.235 30 0 5 )\r\n)\r\n",
          "one block in the companion: " + (model.companions().empty() ? std::string() : model.companions().begin()->second));
    check(model.stand(lamp, "load", {0.5f, -0.25f, 1.235f, 30.0f, 0.0f, 5.0f}, "Load").empty() && undo.size() == 1, "where it stands: no step");
    check(model.stand(lamp, "load", {0.5f, -0.25f, 1.235f, 45.0f, 0.0f, 5.0f}, "Load").empty() && undo.undo_name() == "Turned: Load" && undo.undo() && at(lamp, "load").yaw == 30.0f, "turned, and undone");
    check(undo.undo() && at(lamp, "load").none() && model.companions().empty() && !model.unsaved(), "undone: nothing is said");
    check(undo.redo() && model.stand_back(lamp, "load", "Load").empty() && undo.undo_name() == "As in the file: Load" && model.companions().empty() && !model.unsaved(), "taken back: nothing is said either");

    // A lamp: the car's lamps are said, its own states moved alike.
    const auto lights = [&](const editor::StockItem& item) { return model.car(item).lights; };
    const auto file = model.file(lamp).lights;
    auto to = at(lamp, "lamp:0");
    to.x = 1.0f, to.y = 1.7f;
    check(model.stand(lamp, "lamp:0", to, "Glow 1").empty() && undo.undo_name() == "Moved: Glow 1" && at(lamp, "lamp:0") == to, "a lamp moved");
    check(std::abs(lights(lamp)[0].states[1].position[0] - 1.1f) < 1e-5f && std::abs(lights(lamp)[0].states[1].position[1] - 1.7f) < 1e-5f && lights(lamp)[0].states[1].azimuth[1] == 10.0f, "its other state with it");
    check(lights(lamp).size() == 3 && lights(lamp)[0].texture == file[0].texture && lights(lamp)[0].states[1].colour == file[0].states[1].colour && lights(lamp)[1].states[0].position == file[1].states[0].position &&
              lights(lamp)[1].states[0].elevation == file[1].states[0].elevation && lights(lamp)[1].unit == 3,
          "the others to the last digit");
    check(model.changed(lamp) == std::vector<std::string>{"lights"} && model.standing(lamp, "lamp:0")->changed && !model.standing(lamp, "lamp:1")->changed, "the lamps are the project's now");
    const auto with_one = model.companions();
    auto turned = at(lamp, "lamp:1");
    turned.yaw = -170.0f, turned.roll = 20.0f;
    check(model.stand(lamp, "lamp:1", turned, "Beam 2").empty() && undo.undo_name() == "Turned: Beam 2" && close(at(lamp, "lamp:1"), {-0.4f, 3.5123456f, -8.0f, -170.0f, 2.123456f, 0.0f}) &&
              std::abs(lights(lamp)[1].states[0].azimuth[1] - 10.0f) < 1e-3f && lights(lamp)[1].states[0].position == file[1].states[0].position,
          "a beam turned: it does not lean, its place to the last digit");
    check(undo.undo() && model.companions() == with_one && model.stand_back(lamp, "lamp:0", "Glow 1").empty() && model.companions().empty() && model.changed(lamp).empty(), "the last one taken back: the files' own lamps");
    // Beside another change, and back with the Inspector's own ways.
    check(model.stand(lamp, "lamp:2", {0.0f, 3.0f, 8.0f, 0.0f, -5.0f, 0.0f}, "Beam 3").empty() && model.set(one, "mass", number(61500.0)).empty() && model.changed(lamp) == std::vector<std::string>{"mass", "lights"},
          "a lamp and a mass");
    check(model.reset(one, {"lights"}).empty() && model.companions().begin()->second == "Wagon (\r\n\tMass ( 61.5t )\r\n)\r\n" && undo.undo() && at(lamp, "lamp:2").y == 3.0f, "the lamps alone taken back");
    check(model.reset(one).empty() && model.companions().empty(), "everything taken back");

    // Lamps already in a companion: three numbers of them change.
    check(at(own, "lamp:0").x == -1.0f && at(own, "lamp:1").yaw == 5.0f && lights(own).size() == 2, "a mod's own lamps");
    check(model.stand(own, "lamp:0", {-1.25f, 2.5f, 3.0f, 0.0f, 12.0f, 0.0f}, "Glow 1").empty(), "one of them moved");
    auto wanted = by_hand;
    const std::string left = "Radius ( 0.2 ) Position ( -1.0 2.50 3 )";
    wanted.replace(wanted.find(left), left.size(), "Radius ( 0.2 ) Position ( -1.25 2.5 3 ) Azimuth ( 0 0 0 ) Elevation ( 12 0 0 )");
    const auto got = model.companions().empty() ? std::string() : model.companions().begin()->second;
    check(got == wanted, "only its numbers are others: " + got);
    check(undo.undo() && model.companions().empty() && model.stand(own, "lamp:1", {1.5f, 2.5f, 3.0f, 5.0f, 0.0f, 0.0f}, "Glow 2").empty() && model.stand_back(own, "lamp:1", "Glow 2").empty() && model.changed(own).empty(),
          "taken back: as the mod has it");
    check(model.reset(std::vector{own}).empty() && model.companions().empty(), "nothing left of it");

    // Another program writes into the file meanwhile: both stay, and the step comes back.
    const auto saved = project / "Trains" / "TRAINSET" / "Lamp" / "lamp.eng.openrts";
    to = at(lamp, "lamp:0");
    to.x = 1.0f;
    check(model.set(one, "mass", number(61500.0)).empty() && model.save().empty() && model.stand(lamp, "lamp:0", to, "Glow 1").empty(), "saved, then a lamp");
    write(saved, "Wagon (\r\n\tMass ( 61.5t )\r\n\tNumWheels ( 6 ) # by hand\r\n)\r\n");
    check(model.stand(lamp, "load", {.y = 1.0f}, "Load").empty() && model.car(lamp).wheels == 6 && at(lamp, "lamp:0") == to && at(lamp, "load").y == 1.0f, "another program's words taken, the lamp stays moved");
    check(undo.undo() && at(lamp, "load").none() && at(lamp, "lamp:0") == to && undo.undo() && at(lamp, "lamp:0").x == 0.7f && model.car(lamp).wheels == 6 && model.car(lamp).mass == 61500.0f, "both undone, the words stay");
    check(undo.redo() && undo.redo() && at(lamp, "lamp:0") == to && at(lamp, "load").y == 1.0f && model.save().empty() && !model.unsaved(), "done again and saved");
    {
        openrts::core::Vfs with;
        with.mount_directory(game);
        with.mount_directory(project, {.layer = openrts::core::VfsLayer::mod, .priority = 1});
        with.build_index();
        const auto read = formats::load_wagon(with, "Lamp", "lamp", true);
        check(read.ok() && read.freight_place.y == 1.0f && read.lights.size() == 3 && read.lights[0].states[0].position[0] == 1.0f && read.lights[1].states[0].position == file[1].states[0].position,
              "the game has both there");
    }
    check(tree(game) == was, "the game's files are as they were");
}

void texts(editor::CarDataModel& model) {
    const auto said = [&](const char* path, const double value) { return editor::car_data_text(*model.field(the_loco, path), number(value)); };
    check(said("mass", 61500.0) == "61.5 t" && said("brakes.max_brake_force", 250000.0) == "250 kN" && said("engine.max_velocity", 100.0 / 3.6) == "100 km/h" && said("length", 14.73) == "14.73 m",
          "numbers for people: " + said("mass", 61500.0) + ", " + said("brakes.max_brake_force", 250000.0) + ", " + said("engine.max_velocity", 100.0 / 3.6) + ", " + said("length", 14.73));
    check(said("mass", 80.0) == "80 kg" && said("mass", 0.0) == "0 t", "a small one in its own unit: " + said("mass", 80.0));
    check(said("brakes.equipment", 5.0) == "triple valve, EP brake" && said("brakes.equipment", 0.0) == "none" && said("couplings.1.type", 2.0) == "chain coupling" &&
              editor::car_data_text(*model.field(the_loco, "brakes.shoe"), text("unknown")) == "by the car's kind",
          "bits and choices by their names: " + said("brakes.equipment", 5.0) + ", " + said("couplings.1.type", 2.0));
    check(editor::car_data_label(*model.field(the_loco, "couplings.2.type")) == "Kind of coupler, at the front" && editor::car_data_label(*model.field(the_loco, "engine.line_voltages.2.max_voltage")) == "Voltage up to, 2",
          "a list's item says which one it is: " + editor::car_data_label(*model.field(the_loco, "couplings.2.type")));
    // Every word of the description has its Russian.
    std::set<std::string_view> known;
    for (const auto& [english, russian] : openrts::ui::russian_texts()) known.insert(english);
    const auto translated = [&](const std::string_view words, const std::string& path) {
        for (std::size_t at = 0; at <= words.size();) {
            const auto end = (std::min)(words.find('|', at), words.size());
            const auto word = words.substr(at, end - at);
            const bool letters = std::any_of(word.begin(), word.end(), [](const char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); });
            check(!letters || known.contains(word), "no Russian for \"" + std::string(word) + "\" (" + path + ")");
            at = end + 1;
        }
    };
    for (const auto& field : model.fields(the_loco)) {
        const auto& meta = field.member->meta;
        check(!meta.label.empty() && !field.group.empty(), field.path + " has a label and stands under something");
        for (const auto words : {meta.label, meta.unit, field.group, meta.items, meta.names, meta.bits}) translated(words, field.path);
    }
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::russian);
    check(said("mass", 61500.0) == "61.5 т" && said("brakes.max_brake_force", 250000.0) == "250 кН", "and in Russian: " + said("mass", 61500.0) + ", " + said("brakes.max_brake_force", 250000.0));
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
}

// ---- the installation -------------------------------------------------------

int installation(const fs::path& root, const fs::path& scratch, const std::size_t part, const std::size_t parts) {
    openrts::core::Vfs vfs;
    auto config = openrts::core::load_installation_config(root);
    config.folders = {"TRAINS"};
    openrts::core::mount_installation(vfs, root, config);
    const auto stock = editor::list_stock(vfs);
    check(stock.size() > 1000, "the installation's cars: " + std::to_string(stock.size()));
    const auto project = scratch / ("part" + std::to_string(part));
    std::error_code error;
    fs::remove_all(project, error);
    fs::create_directories(project);
    std::size_t read_cars = 0, unread = 0, set = 0, nothing_set = 0, own_companions = 0;
    std::map<std::string, std::size_t> tried;
    std::optional<editor::CarDataModel> model;
    for (std::size_t i = part; i < stock.size(); i += parts) {
        const auto& item = stock[i];
        // A new model now and then: it keeps every car it has read.
        if (!model || (i / parts) % 64 == 0) {
            model.emplace();
            model->set_vfs(&vfs);
            model->set_installation(root);
            model->set_project(project);
        }
        const auto name = item.folder + "/" + item.name + (item.engine ? ".eng" : ".wag");
        const auto& car = model->file(item);
        const auto plain = formats::load_wagon(vfs, item.folder, item.name, item.engine);
        check(car.error == plain.error, name + ": the same error as the game's: " + car.error + " / " + plain.error);
        if (!model->locked(item).empty() || !car.ok()) {
            ++unread;
            if (!car.ok()) std::cout << name << ": " << car.error << '\n';
            continue;
        }
        ++read_cars;
        const auto fields = model->fields(item);
        const auto companions = model->companions();
        if (const auto own = formats::wagon_override_path(item.folder, item.name, item.engine); vfs.exists(own)) ++own_companions;
        const editor::StockItem items[] = {item};
        const auto was = values(*model, item);
        // One field of the car's, another one from car to car; the next when
        // its value is one the game does not read there.
        bool done = false;
        for (std::size_t k = 0; k < fields.size() && !done; ++k) {
            const auto& field = fields[(i * 7 + k) % fields.size()];
            if (!field.kept) continue;
            const auto now = model->value(item, field.path);
            if (!now) continue;
            for (const auto& other : others(field, now->now)) {
                if (!model->set(items, field.path, other).empty()) continue;
                done = true;
                break;
            }
            if (!done) continue;
            ++tried[field.path];
            const auto after = model->value(item, field.path);
            check(after && after->changed && json5::write(after->now) != json5::write(now->now), name + ": " + field.path + " is another");
            for (const auto& [path, value] : values(*model, item))
                if (path != field.path && value != was.at(path) && !follows(path, field.path)) check(false, name + ": " + field.path + " set, and " + path + " went from " + was.at(path) + " to " + value);
            const auto why = model->reset(items, {field.path});
            check(why.empty() && values(*model, item) == was, name + ": " + field.path + " taken back: " + why);
            const auto after_all = model->companions();
            check(after_all == companions, name + ": " + field.path + " set and taken back: the companion is as it was");
            if (after_all != companions && failures < 20)
                for (const auto& [path, bytes] : after_all) std::cerr << "--- " << path << '\n' << bytes << "\n---\n";
        }
        if (done) ++set;
        else ++nothing_set;
        if (failures > 60) {
            std::cerr << "too many failures: stopped at " << name << '\n';
            break;
        }
    }
    check(model && !model->unsaved() && model->save().empty() && tree(project).empty(), "nothing changed is left: nothing to save");
    std::cout << "part " << part << " of " << parts << ": " << read_cars << " cars read, " << unread << " with an error of their own, a value set and taken back on " << set
              << ", none could be on " << nothing_set << "; with a companion among the game's files " << own_companions << "; fields tried: " << tried.size() << '\n';
    fs::remove_all(project, error);
    return failures == 0 ? 0 : 1;
}

} // namespace

// The car's points with names and the models on them: read, put, called
// otherwise, taken away, each one step and undone to the letter; the files'
// own ones; what would not be read back is refused; files of the project's
// called otherwise.
void points(const fs::path& root) {
    using Attach = formats::CarAttach;
    using Seen = Attach::Shown;
    const auto game = root / "points", project = root / "points_project";
    const auto folder = game / "TRAINS" / "TRAINSET" / "Box";
    const std::string car = "Wagon ( box Type ( Freight ) WagonShape ( s.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) TripleValveRatio ( 2.5 ) )";
    write(folder / "box.wag", car);
    write(folder / "own.wag", car);
    const std::string by_hand = "Wagon (\r\n\tORTSAttach ( Lamp 1 2 3 Model ( lamp.s ) ) # by hand\r\n\tORTSAttach ( \"Tail mast\" 0 4 -6.5 90 Node ( \"Bogie1\" ) Model ( \"Models/Mast.glb\" ) Shown ( outside ) )\r\n\tMass ( 23t )\r\n)\r\n";
    write(folder / "own.wag.openrts", by_hand);
    write(folder / "ladder.s", "a shape of the car's folder");
    write(folder / "mine.wag", "Wagon ( mine Type ( Freight ) WagonShape ( s.s ) Size ( 3m 4m 14m ) Mass ( 22t ) WheelRadius ( 0.475m ) NumWheels ( 4 ) ORTSAttach ( Step 1 0.5 5 Model ( step.s ) ) )");
    fs::create_directories(project);
    const auto was = tree(game);
    openrts::core::Vfs vfs;
    vfs.mount_directory(game);
    vfs.build_index();

    // The words themselves.
    const auto said = [&](const std::string& words) { return formats::load_wagon(vfs, "Box", "box", false, {}, "Wagon ( " + words + " )").attached; };
    check(said("Mass ( 22t )").empty() && said("ORTSAttach ( )").empty() && said("ORTSAttach ( \"Alone\" )").empty(), "no points, one with no name, one taken away");
    check(said("ORTSAttach ( \"The Mast\" 1 -2 3.5 )") == std::vector<Attach>{{.name = "The Mast", .place = {1.0f, -2.0f, 3.5f}}}, "a point alone, its name as it is written");
    const auto all = said("ORTSAttach ( A 1 2 3 90 -5 10 Shown ( Inside ) Model ( \"Models/A b.glb\" ) Node ( DOOR_L ) ) ORTSAttach ( a 7 7 7 ) ORTSAttach ( B 0 0 0 Shown ( nobody ) New ( word 1 ) )");
    check(all == std::vector<Attach>{{"A", {1.0f, 2.0f, 3.0f, 90.0f, -5.0f, 10.0f}, "DOOR_L", "Models/A b.glb", Seen::inside}, {.name = "B"}}, "all it can say, the first of a name, a word not known passed over");
    check(said("ORTSAttach ( \"far\" nan inf 3 )") == std::vector<Attach>{{.name = "far", .place = {0.0f, 0.0f, 3.0f}}}, "numbers that are none");
    const Attach full{"Крепление (1)", {-1.25f, 0.5f, 6.0f, -90.0f, 12.5f, 0.0f}, "BOGIE1", "Models/Щит.glb", Seen::outside};
    auto back = full;
    back.name = formats::attach_name(full.name);
    check(back.name == "Крепление [1]" && formats::attach_name("  \"a\"\tb  ") == "a b", "a name as it can be written: " + formats::attach_name("  \"a\"\tb  "));
    check(said(formats::write_attach(full)) == std::vector<Attach>{back}, "written and read back: " + formats::write_attach(full));
    // In a car's own file and a companion of two bytes a letter, as MSTS's are.
    const std::string own_words = "Wagon ( two Type ( Freight ) WagonShape ( s.s ) Size ( 3m 4m 14m ) Mass ( 22t ) ORTSAttach ( \"The Mast\" 1 2 3 Node ( BOGIE1 ) Model ( Models/Mast.glb ) ) )";
    write(folder / "two.wag", utf16(own_words));
    write(folder / "two.wag.openrts", utf16("Wagon ( ORTSAttach ( Lamp 0 0 1 Model ( Lamp.s ) ) )"));
    write(folder / "mark.wag", own_words);
    write(folder / "mark.wag.openrts", "\xEF\xBB\xBF" "Wagon ( ORTSAttach ( Lamp 0 0 1 Model ( Lamp.s ) ) )"); // the Notepad's
    write(folder / "mark.rtswag", "Wagon ( ORTSAttach ( Bell 0 1 0 Model ( Bell.s ) ) )"); // RTS's own companion
    const std::vector<Attach> theirs{{.name = "Lamp", .place = {0.0f, 0.0f, 1.0f}, .model = "Lamp.s"}, {.name = "The Mast", .place = {1.0f, 2.0f, 3.0f}, .node = "BOGIE1", .model = "Models/Mast.glb"}};
    vfs.rescan_all();
    check(formats::load_wagon(vfs, "Box", "two", false).attached == theirs, "names in the letters a file of two bytes a letter has");
    check(formats::load_wagon(vfs, "Box", "mark", false).attached == std::vector<Attach>{theirs[0], {.name = "Bell", .place = {0.0f, 1.0f, 0.0f}, .model = "Bell.s"}, theirs[1]},
          "and a companion with the mark of UTF-8, one of RTS's under it");
    for (const char* name : {"two.wag", "two.wag.openrts", "mark.wag", "mark.wag.openrts", "mark.rtswag"}) fs::remove(folder / name);
    vfs.rescan_all();
    std::string many;
    for (int i = 0; i < 300; ++i) many += "ORTSAttach ( p" + std::to_string(i) + " 0 0 " + std::to_string(i) + " ) ";
    check(said(many).size() == formats::most_attached, "no more than a car can have");

    editor::UndoStack undo;
    editor::CarDataModel model;
    model.set_undo(&undo);
    model.set_vfs(&vfs);
    const editor::StockItem box{.folder = "Box", .name = "box"}, own{.folder = "Box", .name = "own"}, one_own[] = {own}, one_box[] = {box};
    const Attach mast{.name = "Mast", .place = {0.5f, 3.0f, -6.0f}, .model = "Models/mast.glb"};
    check(!model.put_attach(box, mast, {}, "Put").empty() && model.companions().empty(), "no project: only shown");
    model.set_project(project);
    const auto text = [&](const editor::StockItem& item) {
        for (const auto& [path, bytes] : model.companions())
            if (path.find("/" + item.name + ".wag") != std::string::npos) return bytes;
        return std::string("nothing");
    };
    const auto points = [&](const editor::StockItem& item) { return model.car(item).attached; };

    // A new one.
    check(model.put_attach(box, mast, {}, "Put on the car").empty() && undo.size() == 1 && undo.undo_name() == "Put on the car" && points(box) == std::vector<Attach>{mast}, "a new point, one step");
    check(text(box) == "Wagon (\r\n\tORTSAttach ( \"Mast\" 0.5 3 -6 Model ( \"Models/mast.glb\" ) )\r\n)\r\n", "one block in the companion: " + text(box));
    check(model.changed(box) == std::vector<std::string>{"attached"} && model.unsaved(box) && !model.standing(box, "attach:mast")->changed && model.standing(box, "attach:mast")->leans, "it is the project's; there is nowhere to take its place back to");
    check(!model.put_attach(box, {.name = " mast "}, {}, "Another").empty() && !model.put_attach(box, {.name = "\""}, {}, "None").empty() && undo.size() == 1 && points(box).size() == 1, "a name there is, no name: refused");
    check(model.free_attach_name(box, "MAST") == "MAST 2" && model.free_attach_name(box, "Lamp") == "Lamp" && model.free_attach_name(box, "") == "Point", "a name nobody has");
    // Words of a car's file in its name or its model's would be read as the car's.
    for (const auto* name : {"Mass ( 5t )", "wagonshape", "the size"}) {
        const auto why = model.put_attach(box, {.name = name}, {}, "Word");
        const auto now = model.car(box);
        check(now.mass == 22000.0f && now.shape == "s.s" && now.width == 3.0f && now.length == 14.0f, std::string("a name with a word of the file's changes nothing else: ") + name + ", " + why);
        if (why.empty()) (void)undo.undo();
        check(points(box) == std::vector<Attach>{mast}, std::string("and nothing is left of it: ") + name);
    }

    // Moved, called otherwise (its place in the file kept), on a node, taken away.
    const auto size = undo.size();
    check(model.stand(box, "attach:mast", {1.0f, 3.0f, -6.0f, 45.0f, 0.0f, 10.0f}, "Mast").empty() && undo.undo_name() == "Moved: Mast" && points(box)[0].place == formats::CarPlace{1.0f, 3.0f, -6.0f, 45.0f, 0.0f, 10.0f} &&
              points(box)[0].model == mast.model,
          "moved with the gizmo: it alone");
    check(model.put_attach(box, {.name = "Second"}, {}, "Second").empty() && points(box).size() == 2, "a second one with no model");
    auto other = points(box)[0];
    other.name = "Front mast", other.node = "MAIN", other.shown = Seen::inside;
    check(model.put_attach(box, other, "mast", "Renamed").empty() && points(box) == std::vector<Attach>{other, {.name = "Second"}}, "called otherwise, in its place in the list: " + text(box));
    check(!model.standing(box, "attach:mast") && model.standing(box, "attach:front mast"), "by its new name now");
    check(!model.put_attach(box, {.name = "second"}, "Front mast", "Taken").empty() && !model.put_attach(box, {.name = "x"}, "nobody", "None").empty(), "another's name, one that is not there");
    const auto two = text(box);
    check(model.take_attach(box, "FRONT MAST").empty() && points(box).size() == 1 && undo.undo() && text(box) == two, "taken away, undone to the letter");
    while (undo.size() > size && undo.undo()) {}
    while (undo.undo()) {}
    check(model.companions().empty() && !model.unsaved(), "all undone: nothing is said");
    while (undo.redo()) {}
    check(points(box).size() == 1 && points(box)[0].name == "Second", "and done again");
    check(model.reset(one_box).empty() && model.companions().empty() && undo.undo() && points(box).size() == 1 && model.reset(one_box, {"attached"}).empty() && points(box).empty(), "the points taken back with all, and alone");

    // Those of the files.
    const auto file = points(own);
    check(file.size() == 2 && file[0].name == "Lamp" && file[1].name == "Tail mast" && file[1].node == "Bogie1" && model.changed(own).empty(), "a mod's own two");
    check(model.take_attach(own, "lamp").empty() && points(own) == std::vector<Attach>{file[1]} && model.changed(own) == std::vector<std::string>{"attached"}, "one of them taken away: " + text(own));
    check(model.car(own).mass == 23000.0f && text(own).find("# by hand") != std::string::npos, "the rest of its companion as it was");
    check(model.put_attach(own, file[0], {}, "Back").empty() && points(own).size() == 2 && model.changed(own).empty(), "put back as the files have it: nothing is changed");
    check(model.stand(own, "attach:tail mast", {0.0f, 4.0f, -6.0f, 90.0f, 0.0f, 0.0f}, "Tail mast").empty() && model.standing(own, "attach:tail mast")->changed && model.standing(own, "attach:tail mast")->file.z == -6.5f &&
              model.stand_back(own, "attach:tail mast", "Tail mast").empty() && points(own) == file && model.changed(own).empty(),
          "moved and back where the files have it");
    auto renamed = file[1];
    renamed.name = "Mast";
    check(model.put_attach(own, renamed, "Tail mast", "Renamed").empty() && points(own).size() == 2 && !model.standing(own, "attach:tail mast") && model.standing(own, "attach:mast"), "the files' own called otherwise: " + text(own));
    const auto why_not = model.reset(one_own);
    check(why_not.empty() && points(own) == file && !model.unsaved(own), "and all as in the files again: " + why_not + ", " + text(own));

    // One the car's own file has (a car whose brakes do not read: that is no
    // matter of its points): the companion says there is none.
    const editor::StockItem mine{.folder = "Box", .name = "mine"};
    const auto step = points(mine);
    check(step.size() == 1 && model.take_attach(mine, "step").empty() && points(mine).empty(), "the car's own one taken away: " + text(mine));
    check(text(mine) == "Wagon (\r\n\tORTSAttach ( \"Step\" )\r\n)\r\n" && model.unsaved(mine), "its name alone says so: " + text(mine));
    check(model.put_attach(mine, step[0], {}, "Back").empty() && points(mine) == step && !model.unsaved(mine), "and put back: nothing to keep: " + text(mine));

    // The game finds a car's words in a file's name too: refused, nothing changed.
    const auto why = model.put_attach(mine, {.name = "Scale", .model = "Models/my Mass (5t).glb"}, {}, "Put");
    check(!why.empty() && model.car(mine).mass == 22000.0f && points(mine) == step, "a name that would change the car's mass: " + why + " " + text(mine));

    // The same words for the game, a note elsewhere; a note lost, a word
    // elsewhere, another value are not the same.
    const auto same_words = [](const std::string& a, const std::string& b) {
        std::string error;
        const auto one = formats::CarCompanion::parse(a, error), other = formats::CarCompanion::parse(b, error);
        return one && other && one->same_words(*other);
    };
    const std::string noted = "Wagon ( Mass ( 1t ) # by hand\r\n Size ( 1m 2m 3m ) Comment ( mine ) )";
    check(same_words(noted, "Wagon (\n# by hand\nMass ( 1t )\nComment ( mine )\nSize ( 1m 2m 3m )\n)"), "a note and a comment elsewhere");
    check(!same_words(noted, "Wagon ( Mass ( 1t ) Size ( 1m 2m 3m ) Comment ( mine ) )") && !same_words(noted, "Wagon ( Mass ( 1t ) # by hand\r\n Size ( 1m 2m 3m ) )"), "a note or a comment lost");
    check(!same_words(noted, "Wagon ( Size ( 1m 2m 3m ) # by hand\r\n Mass ( 1t ) Comment ( mine ) )") && !same_words(noted, "Wagon ( Mass ( 1t ) # by hand\r\n Size ( 2m 1m 3m ) Comment ( mine ) )"), "blocks and values in another order");

    // Files of Content under other names: in what is saved (the move changed
    // the file on the disk) and in what is not.
    check(model.put_attach(box, mast, {}, "Put").empty() && model.put_attach(box, {.name = "Shape", .model = "post.s"}, {}, "Put").empty() && model.save().empty(), "saved");
    const auto on_disk = project / "Trains" / "TRAINSET" / "Box" / "box.wag.openrts";
    auto bytes = read(on_disk);
    check(bytes.find("Models/mast.glb") != std::string::npos, "in the project's file");
    check(model.put_attach(box, {.name = "New", .model = "Models/mast.glb"}, {}, "Put").empty(), "one more, not saved");
    if (const std::string old = "Models/mast.glb"; bytes.find(old) != std::string::npos) {
        bytes.replace(bytes.find(old), old.size(), "Masts/one.glb");
        write(on_disk, bytes);
    }
    model.files_moved({{"Models/mast.glb", "Masts/one.glb"}, {"SHAPES/post.s", "SHAPES/pole.s"}});
    check(points(box).size() == 3 && points(box)[0].model == "Masts/one.glb" && points(box)[1].model == "pole.s" && points(box)[2].model == "Masts/one.glb", "all of them name the files as they are called now: " + text(box));
    model.files_moved({{"Masts/one.glb", "Models/mast.glb"}});
    check(points(box)[2].model == "Models/mast.glb" && points(box)[1].model == "pole.s", "and back");
    // Not one of the car's folder by the same name.
    check(model.put_attach(box, {.name = "Ladder", .model = "ladder.s"}, {}, "Put").empty(), "a file of the car's folder");
    model.files_moved({{"SHAPES/ladder.s", "SHAPES/other.s"}});
    check(points(box).back().name == "Ladder" && points(box).back().model == "ladder.s", "the car's own keeps its name: " + text(box));

    // One taken away here, another program's change of the file meanwhile:
    // both are in it.
    check(model.save().empty() && points(box).size() == 4 && model.take_attach(box, "Shape").empty(), "saved, one taken away");
    bytes = read(on_disk);
    check(bytes.find("\"Shape\"") != std::string::npos && bytes.starts_with("Wagon (\r\n"), "it is in the file yet: " + bytes);
    write(on_disk, "Wagon (\r\n\tMass ( 30t )\r\n" + bytes.substr(std::string_view("Wagon (\r\n").size()));
    check(model.put_attach(box, {.name = "Extra"}, {}, "Put").empty() && model.car(box).mass == 30000.0f, "another program's mass: " + text(box));
    const auto names = [&] {
        std::string all;
        for (const auto& one : points(box)) all += one.name + ",";
        return all;
    };
    check(names() == "Mast,New,Ladder,Extra,", "and what was taken away here stays away: " + names());
    // Not saved, and the editor's end: the autosave's copy has them, and puts
    // them back not saved.
    std::vector<editor::UnsavedPart> parts;
    model.unsaved_parts(parts);
    check(parts.size() == 1, "one car is not saved");
    openrts::project::AutosaveCopy copy;
    for (const auto& part : parts) copy.parts.push_back({.unit = part.unit, .files = model.unsaved_files(part)()});
    editor::CarDataModel after;
    after.set_undo(&undo);
    after.set_vfs(&vfs);
    after.set_project(project);
    check(after.car(box).attached.size() == 4 && after.car(box).attached[1].name == "Shape", "the file as it was saved");
    check(after.restore(copy).empty() && after.car(box).attached == points(box) && after.unsaved(box), "the points put back from the copy");
    check(tree(game) == was, "the game's files are as they were");
}

int main(int argc, char** argv) {
    openrts::ui::set_ui_language(openrts::ui::UiLanguage::english);
    if (argc >= 3)
        return installation(openrts::core::utf8_path(argv[1]), openrts::core::utf8_path(argv[2]), argc > 4 ? std::strtoul(argv[3], nullptr, 10) : 0,
                            argc > 4 ? std::strtoul(argv[4], nullptr, 10) : 1);

    writings();

    const auto root = openrts::tests::test_temp_folder("openrts_car_data_editor_test");
    std::error_code error;
    fs::remove_all(root, error);
    const auto game = root / "game", mod = root / "mod", project = root / "project";
    const auto set = game / "TRAINS" / "TRAINSET";
    write(set / "Loco" / "loco.eng", loco);
    // The same locomotive with neither governor nor distributor said: the rule gives them.
    auto plain = loco;
    for (const std::string gone : {"\tAirBrakesMainMaxAirPressure ( 130 )\n", "\tAirBrakesCompressorRestartPressure ( 110 )\n"}) {
        const auto at = plain.find(gone);
        check(at != std::string::npos, "the test's own text");
        plain.erase(at, gone.size());
    }
    write(set / "Loco" / "bare.eng", plain);
    write(set / "Wag" / "box.wag", utf16(box));
    write(set / "Wag" / "box.rtswag", box_rts);
    write(set / "Wag" / "gon.wag", box);
    write(set / "Wag" / "broken.wag", "Wagon ( broken Type ( Freight ) Size ( 3m 4m 14m ) Mass ( 22t ) )"); // no TripleValveRatio
    // No blank after its bracket: the first word of a companion was not seen (37 of the installation's cars).
    write(set / "Wag" / "tight.wag", "Wagon (tight\r\n" + box.substr(box.find('\n') + 1));
    write(mod / "TRAINS" / "TRAINSET" / "Wag" / "gon.wag.openrts", gon_companion);
    write(game / "TRAINS" / "OPENRTS" / "STOCK" / "test.luau", rule);
    fs::create_directories(project);
    const auto game_was = tree(game), mod_was = tree(mod);

    openrts::core::Vfs vfs;
    vfs.mount_directory(game);
    vfs.mount_directory(mod, {.layer = openrts::core::VfsLayer::mod});
    vfs.build_index();
    editor::UndoStack undo;
    editor::CarDataModel model;
    model.set_undo(&undo);
    const editor::StockItem one_loco[] = {the_loco}, one_box[] = {the_box}, one_gon[] = {the_gon}, one_bare[] = {bare}, two[] = {the_box, the_gon, the_box};
    check(!model.car(the_loco).ok() && !model.locked(the_loco).empty(), "no game's files yet: nothing read");
    model.set_vfs(&vfs);
    model.set_installation(game);

    // What is read, without a project.
    check(model.car(the_loco).ok() && std::abs(model.car(the_loco).mass - 184500.0f) < 1.0f && model.car(the_loco).engine, "the locomotive is read: " + model.car(the_loco).error);
    check(!model.locked(the_loco).empty() && !model.set(one_loco, "mass", number(1000.0)).empty() && undo.size() == 0, "no project: only shown");
    std::set<std::string> not_kept, internal;
    for (const auto& field : model.fields(the_loco)) {
        check(field.member && field.type && model.value(the_loco, field.path), field.path + " has its description and its value");
        if (field.internal) internal.insert(field.path);
        else if (!field.kept) not_kept.insert(field.path);
        if (field.kept) check(formats::CarCompanion::keeps(field.path), field.path + " is kept");
    }
    check(not_kept == std::set<std::string>{"name", "display_name", "lights", "attached", "engine.exclude_pantographs"}, "every other field of the description can be kept: " + [&] {
        std::string names;
        for (const auto& name : not_kept) names += name + " ";
        return names;
    }());
    check(internal.contains("engine.library_module") && internal.contains("engine.cab_view") && !internal.contains("mass"), "the engine's own are told apart");
    check(model.field(the_loco, "couplings.2.break_tension") && model.field(the_loco, "adhesion.4") && model.field(the_loco, "engine.line_voltages.2.max_voltage") &&
              !model.field(the_box, "engine.max_power") && !model.field(the_loco, "couplings.3.type"),
          "lists by their items, an engine's only on a locomotive");

    // Where a value comes from.
    const auto from = [&](const editor::StockItem& item, const char* path) { return model.value(item, path)->from; };
    using From = editor::CarDataFrom;
    check(from(the_box, "mass") == From::file && from(the_box, "brakes.max_brake_force") == From::rts && from(the_box, "brakes.max_release_rate") == From::rts &&
              from(the_box, "brakes.empty_mass") == From::nowhere && from(the_gon, "mass") == From::content && from(the_gon, "length") == From::file &&
              from(bare, "engine.main_reservoir_max") == From::rules && from(the_loco, "engine.max_power") == From::file,
          "the file, RTS's companion, nobody, a mod's companion, the stock rules");

    // Every field, on cars that say much and little, with a companion of a mod's and without.
    model.set_project(project);
    check(model.locked(the_loco).empty(), "a project open: it can be changed: " + model.locked(the_loco));
    each_field(model, the_loco, {}, "the locomotive");
    each_field(model, bare, {}, "the one the rules see");
    // Read only with a handbrake, only with a salon.
    const std::set<std::string> not_there{"brakes.max_handbrake_force", "interior_sound"};
    each_field(model, the_box, not_there, "the wagon");
    each_field(model, the_gon, not_there, "the wagon with a mod's companion");
    check(!model.unsaved() && model.save().empty() && tree(project).empty(), "all taken back: nothing to save");

    {
        const editor::StockItem tight{.folder = "Wag", .name = "tight"}, items[] = {tight};
        check(model.file(tight).mass == 22000.0f && model.set(items, "couplings.2.break_tension", number(750000.0)).empty() && model.car(tight).couplings[1].break_tension == 750000.0f &&
                  model.car(tight).couplings[0].break_tension == 1.0e6f && model.changed(tight) == std::vector<std::string>{"couplings.2.break_tension"},
              "no blank after the bracket: the first of the companion's words is read");
        check(model.reset(items).empty() && !model.unsaved(), "and taken back");
        // One nothing was ever changed in, alone and beside one that was.
        editor::CarDataModel fresh;
        fresh.set_vfs(&vfs);
        fresh.set_project(project);
        const editor::StockItem both[] = {tight, the_box};
        check(fresh.reset(items).empty() && fresh.set(items, "mass", number(30000.0)).empty() && fresh.reset(both).empty() && !fresh.unsaved(), "a car as in its files put back to them");
    }
    project_writings(vfs, root);
    standings(root);
    points(root);

    // The governor's pair: one said, the rules leave both to the companion.
    check(model.set(one_bare, "engine.main_reservoir_max", number(8.5)).empty(), "one of the governor's pressures");
    check(model.value(bare, "engine.compressor_restart")->now.number == 7.5 && !model.value(bare, "engine.compressor_restart")->changed, "the other as the rule gave it");
    check(model.reset(one_bare).empty() && !model.unsaved(), "all of the car taken back");
    // Both, then one taken back: it is said outright, the rules see to neither.
    check(model.set(one_bare, "engine.main_reservoir_max", number(8.5)).empty() && model.set(one_bare, "engine.compressor_restart", number(6.0)).empty() &&
              model.reset(one_bare, {"engine.main_reservoir_max"}).empty(),
          "both of them, one taken back");
    check(model.value(bare, "engine.main_reservoir_max")->now.number == 9.0 && model.value(bare, "engine.compressor_restart")->now.number == 6.0 &&
              model.changed(bare) == std::vector<std::string>{"engine.compressor_restart"},
          "it is the rule's again, the other one stays changed");
    check(model.reset(one_bare, {"engine.compressor_restart"}).empty() && !model.unsaved() && model.companions().empty(), "the other one too: nothing left");

    // The same field of the other end, and a value asked for without where it comes from.
    check(model.field(the_loco, "couplings.1.velocity")->twin == "couplings.2.velocity" && model.field(the_loco, "couplings.2.velocity")->twin == "couplings.1.velocity" &&
              model.field(the_loco, "mass")->twin.empty() && model.field(the_loco, "adhesion.1")->twin.empty(),
          "a coupler's field knows the other coupler's");
    check(model.value(the_gon, "mass", false)->from == From::nowhere && model.value(the_gon, "mass", false)->now.number == 21500.0 && model.value(the_gon, "mass")->from == From::content, "a value without its place");
    check(editor::same_data(text("Box.S"), text("box.s")) && !editor::same_data(text("1"), number(1.0)) && editor::same_data(number(0.5), number(0.5)) && !editor::same_data(number(0.5), number(0.25)), "the same value");

    // Both couplers at once, one step.
    {
        const auto size = undo.size();
        const std::vector<std::string> both{"couplings.1.break_tension", "couplings.2.break_tension"};
        check(model.set(one_loco, both, number(2.0e6)).empty() && undo.size() == size + 1 && undo.undo_name() == "Car data: Breaks at, stretched", "both couplers, one step: " + undo.undo_name());
        check(model.car(the_loco).couplings[0].break_tension == 2.0e6f && model.car(the_loco).couplings[1].break_tension == 2.0e6f, "both couplers have it");
        check(model.reset(one_loco, both).empty() && undo.size() == size + 2 && !model.unsaved(), "and both taken back");
    }

    // The steps: one for several cars, the same file twice is one car.
    const auto steps = undo.size();
    check(model.set(two, "mass", number(61500.0)).empty() && undo.size() == steps + 1 && undo.undo_name() == "Car data: Mass", "one step for several cars: " + undo.undo_name());
    check(model.car(the_box).mass == 61500.0f && model.car(the_gon).mass == 61500.0f && model.file(the_box).mass == 22000.0f && model.file(the_gon).mass == 21500.0f, "each has the new mass, its files the old");
    check(model.changed(the_box) == std::vector<std::string>{"mass"} && model.unsaved(the_box) && model.unsaved_files().size() == 2, "what is changed and not saved");
    const auto gon_text = model.companions().at("TRAINS/TRAINSET/Wag/gon.wag.openrts");
    auto wanted_text = gon_companion;
    wanted_text.replace(wanted_text.find("21.5t"), 5, "61.5t");
    check(gon_text == wanted_text, "the mod's companion with the one number changed: " + gon_text);
    check(model.companions().at("TRAINS/TRAINSET/Wag/box.wag.openrts") == "Wagon (\r\n\tMass ( 61.5t )\r\n)\r\n", "a new one says only what is changed");
    check(undo.undo() && model.car(the_box).mass == 22000.0f && model.car(the_gon).mass == 21500.0f && !model.unsaved() && model.companions().empty(), "undone: as before");
    check(undo.redo() && model.car(the_box).mass == 61500.0f && model.unsaved(), "and done again");
    check(model.set(one_box, "mass", number(61500.0)).empty() && undo.size() == steps + 1, "the value it has: no step");
    const auto before_refused = model.companions();

    // What is refused, in words; nothing changes.
    const auto no = [&](const std::span<const editor::StockItem> items, const char* path, const json5::Value& value, const std::string& part) {
        const auto size = undo.size();
        const auto why = model.set(items, path, value);
        check(why.find(part) != std::string::npos && undo.size() == size && model.companions() == before_refused, std::string(path) + " refused: \"" + why + "\"");
    };
    no(one_box, "mass", number(-5.0), "no less than 1 kg");
    no(one_box, "mass", text("heavy"), "does not fit");
    no(one_box, "mass", number(std::nan("")), "a number is expected");
    no(one_box, "length", number(0.0), "does not read the car");
    no(one_box, "brakes.max_handbrake_force", number(1000.0), "no handbrake, tick it");
    no(one_box, "interior_sound", text("salon.sms"), "no salon");
    no(one_box, "engine.max_power", number(1000.0), "no data named");
    no(one_box, "nothing.here", number(1000.0), "no data named");
    no(one_loco, "name", text("another"), "only shown");
    no(one_loco, "engine.cab_view", flag(false), "only shown");
    no(one_loco, "kind", text("unknown"), "no words");
    const editor::StockItem away[] = {{.folder = "../../../away", .name = "box"}}, missing[] = {{.folder = "Wag", .name = "missing"}};
    no(away, "mass", number(1000.0), "");
    no(missing, "mass", number(1000.0), "not read");
    check(!model.set(away, "mass", number(1000.0)).empty() && model.companion_file(away[0]).empty(), "a folder outside the trains: refused");

    // Saved: the project's own files, nothing else.
    check(model.save().empty() && !model.unsaved(), "saved");
    const auto box_file = project / "Trains" / "TRAINSET" / "Wag" / "box.wag.openrts", gon_file = project / "Trains" / "TRAINSET" / "Wag" / "gon.wag.openrts";
    check(tree(project).size() == 2 && read(box_file) == "Wagon (\r\n\tMass ( 61.5t )\r\n)\r\n" && read(gon_file) == wanted_text && model.companion_file(the_box) == box_file, "the two companions are in the project");
    check(tree(game) == game_was && tree(mod) == mod_was, "the game's files are as they were");
    {
        // The game with the project's Trains among its files.
        openrts::core::Vfs with;
        with.mount_directory(game);
        with.mount_directory(mod, {.layer = openrts::core::VfsLayer::mod});
        with.mount_directory(project, {.layer = openrts::core::VfsLayer::mod, .priority = 1});
        with.build_index();
        check(formats::load_wagon(with, "Wag", "box", false).mass == 61500.0f && formats::load_wagon(with, "Wag", "gon", false).mass == 61500.0f, "the game reads the new mass");
        // The project opened again.
        editor::CarDataModel again;
        again.set_vfs(&vfs);
        again.set_project(project);
        check(again.car(the_box).mass == 61500.0f && again.value(the_box, "mass")->from == From::project && !again.unsaved() && again.companions() == model.companions(), "the project opened again: as saved");
    }
    // Taken back and saved: a companion that says nothing goes.
    check(model.reset(one_box, {"mass"}).empty() && model.unsaved() && model.save().empty() && !fs::exists(box_file) && fs::exists(gon_file), "a companion that says nothing is taken away");
    check(undo.undo() && model.car(the_box).mass == 61500.0f && model.unsaved() && model.save().empty() && read(box_file) == "Wagon (\r\n\tMass ( 61.5t )\r\n)\r\n", "undone and saved: it is back");

    // Another program wrote into the file meanwhile: both stay.
    write(box_file, "Wagon (\r\n\tMass ( 61.5t )\r\n\tNumWheels ( 6 ) # by hand\r\n)\r\n");
    check(model.set(one_box, "length", number(16.0)).empty() && model.car(the_box).wheels == 6 && model.car(the_box).length == 16.0f, "what another program wrote is taken");
    write(box_file, "Wagon (\r\n\tMass ( 61.5t )\r\n\tNumWheels ( 8 ) # by hand\r\n)\r\n");
    check(model.save().empty() && !model.unsaved(), "saved over another program's words");
    check(read(box_file) == "Wagon (\r\n\tMass ( 61.5t )\r\n\tNumWheels ( 8 ) # by hand\r\n\tSize ( 3m 4m 16m )\r\n)\r\n" && model.car(the_box).wheels == 8, "both are in it: " + read(box_file));

    // The steps made before another program's words come back all the same:
    // the other cars' to the letter, this one's values where they still stand.
    {
        const double gon_mass = model.car(the_gon).mass, box_mass = model.car(the_box).mass;
        check(model.set(one_gon, "mass", number(30000.0)).empty() && model.set(one_box, "mass", number(50000.0)).empty(), "two steps");
        write(box_file, "Wagon (\r\n\tMass ( 61.5t )\r\n\tNumWheels ( 6 ) # by hand\r\n\tSize ( 3m 4m 16m )\r\n)\r\n");
        check(model.set(one_box, "width", number(3.5)).empty() && model.car(the_box).wheels == 6 && model.car(the_box).mass == 50000.0f, "a third over another program's words");
        check(undo.undo() && model.car(the_box).width == 3.0f && model.car(the_box).mass == 50000.0f && model.car(the_box).wheels == 6, "the third undone");
        check(undo.undo() && model.car(the_box).mass == box_mass && model.car(the_box).wheels == 6 && model.car(the_box).length == 16.0f, "the second undone: the other program's words stay");
        check(undo.undo() && model.car(the_gon).mass == gon_mass, "the first undone, another car's");
        check(undo.redo() && undo.redo() && undo.redo() && model.car(the_gon).mass == 30000.0f && model.car(the_box).mass == 50000.0f && model.car(the_box).width == 3.5f &&
                  model.car(the_box).wheels == 6,
              "all three done again");
        check(undo.undo() && undo.undo() && undo.undo() && model.save().empty() && model.car(the_box).mass == box_mass, "and undone and saved");
    }
#ifdef _WIN32
    // Another program holds the file: said, nothing is lost.
    {
        const auto was = model.companions();
        auto* held = _wfsopen(box_file.c_str(), L"rb", _SH_DENYRW);
        const auto why = model.set(one_box, "mass", number(40000.0));
        check(held && why.find("another program holds it") != std::string::npos && model.companions() == was, "a file another program holds: \"" + why + "\"");
        if (held) std::fclose(held);
        check(model.set(one_box, "mass", number(40000.0)).empty() && undo.undo() && model.companions() == was, "let go: it is changed again");
    }
#endif
    // A set of bits of several cars: the one clicked, each car's others stay.
    {
        const editor::StockItem both[] = {the_box, the_loco};
        const auto bits = [&](const editor::StockItem& item) { return static_cast<int>(model.value(item, "brakes.equipment")->now.number); };
        const auto size = undo.size();
        check(bits(the_box) == 3 && bits(the_loco) == 15, "the two cars' brakes are not alike");
        check(model.set_bit(both, {"brakes.equipment"}, 1, false).empty() && bits(the_box) == 1 && bits(the_loco) == 13 && undo.size() == size + 1, "one of them off at both, one step");
        check(model.set_bit(both, {"brakes.equipment"}, 2, true).empty() && bits(the_box) == 5 && bits(the_loco) == 13, "another on where it was not");
        check(undo.undo() && undo.undo() && bits(the_box) == 3 && bits(the_loco) == 15, "taken back");
    }
    // A companion Notepad saved as UTF-8 with its mark is read, and by the game.
    {
        const std::string words = "Wagon (\r\n\tMass ( 33t )\r\n)\r\n", marked = "\xEF\xBB\xBF" + words;
        check(formats::load_wagon(vfs, "Wag", "box", false, {}, marked).mass == 33000.0f, "the game reads it");
        write(root / "marked" / "Trains" / "TRAINSET" / "Wag" / "box.wag.openrts", marked);
        editor::CarDataModel notepad;
        notepad.set_vfs(&vfs);
        notepad.set_project(root / "marked");
        check(notepad.car(the_box).mass == 33000.0f && !notepad.unsaved() && notepad.set(one_box, "length", number(16.0)).empty() && notepad.save().empty() &&
                  read(root / "marked" / "Trains" / "TRAINSET" / "Wag" / "box.wag.openrts").starts_with("Wagon (\r\n\tMass ( 33t )"),
              "and the editor, which writes it without");
    }

    // A car whose file the game refuses can be put right.
    const editor::StockItem broken[] = {{.folder = "Wag", .name = "broken"}};
    check(!model.car(broken[0]).ok() && model.set(broken, "brakes.triple_valve_ratio", number(2.5)).empty() && model.car(broken[0]).ok(), "a file the game refuses, put right");

    // Never into the installation: not the project itself, not through its folder.
    editor::CarDataModel inside;
    inside.set_vfs(&vfs);
    inside.set_installation(game);
    fs::create_directories(game / "MODS_OPENRTS" / "mine");
    inside.set_project(game / "MODS_OPENRTS" / "mine");
    check(inside.locked(the_box).find("never writes there") != std::string::npos && !inside.set(one_box, "mass", number(1000.0)).empty() && inside.save().empty(), "a project inside the game's folder: only shown");
    fs::remove_all(game / "MODS_OPENRTS", error);
    check(tree(game) == game_was && tree(mod) == mod_was, "the game's files are as they were to the end");

    // Another project: the old one's steps do nothing.
    const auto kept_steps = undo.size();
    model.set_project(root / "other");
    check(model.companions().empty() && model.car(the_box).mass == 22000.0f && undo.undo() && model.companions().empty() && undo.size() == kept_steps - 1, "another project: its own data, the old steps do nothing");

    texts(model);
    fs::remove_all(root, error);
    if (failures == 0) std::cout << "car_data_editor_test: ok\n";
    return failures == 0 ? 0 : 1;
}
