// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include <openrts/track/formula.hpp>

#include <openrts/script/luau.hpp>
#include <openrts/track/drawing.hpp>

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#include <Luau/Ast.h>
#include <Luau/Parser.h>
#include <lua.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <numbers>
#include <regex>

#include <glm/gtc/quaternion.hpp>

namespace openrts::track {

namespace {

using Clock = std::chrono::steady_clock;

constexpr double max_length = 20000.0;     // m
constexpr double base_step = 0.5;          // m: the longest step
constexpr double min_step = 1.0 / 4096.0;  // m: halved no further (a jump)
constexpr double heading_tolerance = 1e-10; // rad per step, Simpson's error
constexpr double height_tolerance = 1e-8;  // m per step
constexpr std::size_t max_steps = 400000;
// A stretch's formulas together: their operations decide (the same on every
// computer: a stretch that is built here is built everywhere); the real
// time is the watchdog of formulas that hang all the same.
constexpr std::uint64_t stretch_operations = 50'000'000;
constexpr auto stretch_watchdog = std::chrono::seconds(10);
constexpr double max_curvature = 1.0; // 1/m: a radius under a metre is wild
constexpr double max_cant = 1000.0;   // mm
constexpr double max_grade = 1000.0;  // per mille
constexpr std::string_view return_prefix = "return ";

glm::dquat rotation_of(const scene::Transform& transform) {
    const auto& q = transform.rotation;
    return glm::dquat(q.w, q.x, q.y, q.z);
}

std::pair<double, double> heading_grade(const glm::dvec3& d) {
    const double plan = std::sqrt(d.x * d.x + d.z * d.z);
    return {std::atan2(d.x, d.z), plan > 1e-12 ? d.y / plan : 0.0};
}

// The names a formula may use.
struct NameCheck : Luau::AstVisitor {
    std::optional<std::pair<Luau::Location, std::string>> bad;
    bool visit(Luau::AstExprGlobal* node) override {
        const std::string_view name = node->name.value ? node->name.value : "";
        if (!bad && name != "s" && name != "L" && name != "math") bad = std::pair{node->location, std::string(name)};
        return true;
    }
};

std::size_t column_in_formula(const Luau::Location& location) {
    if (location.begin.line > 0) return location.begin.column + 1;
    return location.begin.column >= return_prefix.size() ? location.begin.column - return_prefix.size() + 1 : 1;
}

std::string trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return std::string(text);
}

// Luau's "name:line: what" without the place (the formula is one line).
std::string without_place(const std::string& message) {
    const auto first = message.find(':');
    if (first == std::string::npos) return message;
    const auto second = message.find(':', first + 1);
    if (second == std::string::npos) return message;
    bool digits = second > first + 1;
    for (auto i = first + 1; i < second; ++i) digits = digits && std::isdigit(static_cast<unsigned char>(message[i]));
    if (!digits) return message;
    return trimmed(std::string_view(message).substr(second + 1));
}

// Luau's messages people meet most, as the interface's templates (their
// Russian in ui/src/text_editor.cpp) and their parts; others as they are.
FormulaError luau_error(const FormulaField field, const std::optional<std::size_t> column, const std::string& luau, const std::optional<double> at) {
    struct Pattern {
        std::regex match;
        const char* text;
    };
    static const Pattern patterns[] = {
        {std::regex(R"(^Expected identifier when parsing expression, got (.+)$)"), "unexpected %s where a value was expected"},
        {std::regex(R"(^Expected (.+) \(to close (.+) at column (\d+)\), got (.+?)(;.*)?$)"), "%s at column %s is not closed: %s expected, got %s"},
        {std::regex(R"(^Expected (.+?) when parsing .+, got (.+)$)"), "%s expected, got %s"},
        {std::regex(R"(^Expected (.+?), got (.+)$)"), "%s expected, got %s"},
        {std::regex(R"(^Malformed number$)"), "a number written wrong"},
        {std::regex(R"(^attempt to perform arithmetic \(\w+\) on (\S+) and (\S+)$)"), "arithmetic on %s and %s"},
        {std::regex(R"(^attempt to perform arithmetic \(\w+\) on (\S+)$)"), "arithmetic on %s"},
        {std::regex(R"(^attempt to call a (\S+) value$)"), "%s is called, but it is not a function"},
        {std::regex(R"(^attempt to compare (\S+) \S+ (\S+)$)"), "%s cannot be compared with %s"},
        {std::regex(R"(^attempt to index (\S+) with '?([^']+)'?$)"), "%s has no field %s"},
        {std::regex(R"(^invalid argument #(\d+) to '(\w+)' \(number expected, got (.+)\)$)"), "argument %s of %s: a number expected, got %s"},
        {std::regex(R"(^missing argument #(\d+) to '(\w+)'.*$)"), "argument %s of %s is missing"},
        {std::regex(R"(^the script ran past its operations limit$)"), "the formula ran past its operations limit"},
        {std::regex(R"(^the script hung: it ran past its real time limit$)"), "the formula hung: it ran past its real time limit"},
    };
    FormulaError error{field, column, luau, at, {}};
    for (const auto& pattern : patterns) {
        std::smatch found;
        if (!std::regex_match(luau, found, pattern.match)) continue;
        error.message = pattern.text;
        // The parts the template takes (a trailing "; ..." hint left out).
        std::size_t wanted = 0;
        for (const char* c = pattern.text; (c = std::strstr(c, "%s")) != nullptr; c += 2) ++wanted;
        for (std::size_t i = 1; i < found.size() && error.arguments.size() < wanted; ++i) error.arguments.push_back(found[i].str());
        // "(... at column 5) got X": the template's order is what is open,
        // where, what is wanted, what came.
        if (std::string_view(pattern.text).find("is not closed") != std::string_view::npos && error.arguments.size() == 4)
            error.arguments = {error.arguments[1], error.arguments[2], error.arguments[0], error.arguments[3]};
        break;
    }
    return error;
}

std::string number_text(const double value) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.10g", value);
    return buffer;
}

// The quadratic through (0, a), (1/2, b), (1, c) at x in 0..1, and its
// integral from 0 to x (over a unit; times the step's length).
double quadratic(const double a, const double b, const double c, const double x) {
    return a + x * (-3.0 * a + 4.0 * b - c) + x * x * (2.0 * a - 4.0 * b + 2.0 * c);
}
double quadratic_integral(const double a, const double b, const double c, const double x) {
    return a * x + (-3.0 * a + 4.0 * b - c) * x * x / 2.0 + (2.0 * a - 4.0 * b + 2.0 * c) * x * x * x / 3.0;
}

// The formulas compiled in one sandbox, called at s.
class Evaluator {
public:
    struct Value {
        double k = 0.0;     // 1/m, right positive
        double grade = 0.0; // rise per metre
        double cant = 0.0;  // mm
    };

    Evaluator(const FormulaText& formula, std::vector<FormulaError>& errors) : formula_(formula), errors_(errors) {
        length_ = formula.length;
        if (!std::isfinite(length_) || length_ < 0.1 || length_ > max_length) {
            errors_.push_back({FormulaField::length, std::nullopt, "the length must be from 0.1 m to 20 km", std::nullopt, {}});
            return;
        }
        const std::pair<FormulaField, const std::string*> fields[] = {
            {FormulaField::curvature, &formula.curvature}, {FormulaField::cant, &formula.cant}, {FormulaField::grade, &formula.grade}};
        for (const auto& [field, text] : fields) {
            const auto body = trimmed(*text);
            if (field == FormulaField::grade && body.empty()) continue;
            if (auto error = check_formula(*text, field)) {
                errors_.push_back(std::move(*error));
                continue;
            }
            std::string message;
            const std::string source = "f = function(s, L) return (\n" + body + "\n) end\n";
            const auto chunk = script::compile(source, formula_field_key(field), message);
            if (!chunk || !vm_.run(*chunk, message)) {
                errors_.push_back(luau_error(field, std::nullopt, without_place(message), std::nullopt));
                continue;
            }
            auto* thread = vm_.thread();
            lua_getglobal(thread, "f");
            refs_[static_cast<std::size_t>(field)] = lua_ref(thread, -1);
            have_[static_cast<std::size_t>(field)] = true;
            lua_pop(thread, 1);
        }
        started_ = Clock::now();
    }

    [[nodiscard]] bool ok() const noexcept { return errors_.empty(); }

    // Its values at s; nullopt and an error when a formula fails there.
    std::optional<Value> at(const double s) {
        Value v;
        double raw = 0.0;
        if (!call(FormulaField::curvature, s, raw)) return std::nullopt;
        if (formula_.by_radius) {
            if (raw != 0.0 && std::abs(raw) < 1.0 / max_curvature)
                return fail(FormulaField::curvature, s, "the radius is under 1 m (wild)");
            v.k = raw == 0.0 ? 0.0 : -1.0 / raw;
        } else {
            if (std::abs(raw) > max_curvature) return fail(FormulaField::curvature, s, "the curvature is over 1 1/m, a radius under 1 m (wild)");
            v.k = -raw; // the formulas' left positive, the track's right
        }
        if (!call(FormulaField::cant, s, v.cant)) return std::nullopt;
        if (std::abs(v.cant) > max_cant) return fail(FormulaField::cant, s, "the cant is past 1000 mm (wild)");
        if (have_[static_cast<std::size_t>(FormulaField::grade)]) {
            double grade = 0.0;
            if (!call(FormulaField::grade, s, grade)) return std::nullopt;
            if (std::abs(grade) > max_grade) return fail(FormulaField::grade, s, "the grade is past 1000 per mille (wild)");
            v.grade = grade / 1000.0;
        }
        // An empty grade formula: its straight line from the ends is added
        // by the shape (the core is shared by every pair of ends).
        return v;
    }

    [[nodiscard]] double length() const noexcept { return length_; }

private:
    const FormulaText& formula_;
    std::vector<FormulaError>& errors_;
    script::Vm vm_{script::Kind::track_formula};
    std::uint64_t operations_ = 0; // of the stretch so far
    std::array<int, 4> refs_{};
    std::array<bool, 4> have_{};
    double length_ = 0.0;
    Clock::time_point started_;
    std::size_t calls_ = 0;
    std::array<std::uint64_t, 4> spent_{}; // each formula's operations, to blame the heaviest
    std::array<std::uint64_t, 4> values_{}; // and how many values it gave for them

    std::nullopt_t fail(const FormulaField field, const double s, std::string message) {
        errors_.push_back(luau_error(field, std::nullopt, message, s));
        return std::nullopt;
    }

    bool call(const FormulaField field, const double s, double& out) {
        if (!have_[static_cast<std::size_t>(field)]) {
            out = 0.0;
            return true;
        }
        const int ref = refs_[static_cast<std::size_t>(field)];
        // The heaviest formula told, not the one that happened to run.
        const auto slowest = [&] { return static_cast<FormulaField>(std::max_element(spent_.begin(), spent_.end()) - spent_.begin()); };
        if (operations_ > stretch_operations) {
            // The heaviest formula named (its field), with what one value
            // of it costs: what the author is to make simpler.
            const auto heaviest = slowest();
            const auto n = static_cast<std::size_t>(heaviest);
            fail(heaviest, s, "the formulas take too many operations (over 50 million for the stretch): this one takes about %s a value");
            errors_.back().arguments = {std::to_string(spent_[n] / (std::max)(values_[n], std::uint64_t{1}))};
            return false;
        }
        if ((++calls_ & 255u) == 0 && Clock::now() - started_ > stretch_watchdog) {
            fail(slowest(), s, "the formulas hung: over 10 s of real time for the stretch");
            return false;
        }
        auto* thread = vm_.thread();
        lua_getref(thread, ref);
        lua_pushnumber(thread, s);
        lua_pushnumber(thread, length_);
        std::string message;
        const bool ran = vm_.call(2, 1, message);
        spent_[static_cast<std::size_t>(field)] += vm_.last_operations();
        values_[static_cast<std::size_t>(field)] += 1;
        operations_ += vm_.last_operations();
        if (!ran) {
            fail(field, s, without_place(message));
            return false;
        }
        const bool number = lua_type(thread, -1) == LUA_TNUMBER;
        out = number ? lua_tonumber(thread, -1) : 0.0;
        lua_pop(thread, 1);
        if (!number) {
            fail(field, s, "the formula's value is not a number");
            return false;
        }
        if (!std::isfinite(out)) {
            fail(field, s, "the formula's value is not finite (a division by zero?)");
            return false;
        }
        return true;
    }
};

// Gauss-Legendre's five points on 0..1.
constexpr std::array<double, 5> gl_x{0.04691007703066800, 0.2307653449471585, 0.5, 0.7692346550528415, 0.9530899229693320};
constexpr std::array<double, 5> gl_w{0.1184634425280945, 0.2393143352496832, 0.2844444444444444, 0.2393143352496832, 0.1184634425280945};

} // namespace

const char* formula_field_key(const FormulaField field) noexcept {
    switch (field) {
    case FormulaField::length: return "length";
    case FormulaField::curvature: return "curvature";
    case FormulaField::cant: return "cant";
    case FormulaField::grade: return "grade";
    }
    return "?";
}

std::optional<FormulaError> check_formula(const std::string_view text, const FormulaField field) {
    const auto body = trimmed(text);
    if (body.empty()) {
        if (field == FormulaField::grade) return std::nullopt;
        return FormulaError{field, std::nullopt, "the formula is empty", std::nullopt, {}};
    }
    if (const auto line = text.find_first_of("\r\n"); line != std::string_view::npos)
        return FormulaError{field, line + 1, "the formula is one line", std::nullopt, {}};
    const std::string source = std::string(return_prefix) + std::string(text);
    Luau::Allocator allocator;
    Luau::AstNameTable names(allocator);
    const auto parsed = Luau::Parser::parse(source.data(), source.size(), names, allocator);
    if (!parsed.errors.empty()) {
        const auto& e = parsed.errors.front();
        auto error = luau_error(field, column_in_formula(e.getLocation()), e.getMessage(), std::nullopt);
        // "(to close '(' at column N)": N in the formula, not after "return ".
        if (error.message.find("at column") != std::string::npos && error.arguments.size() == 4) {
            const auto column = std::strtoul(error.arguments[1].c_str(), nullptr, 10);
            if (column > return_prefix.size()) error.arguments[1] = std::to_string(column - return_prefix.size());
        }
        return error;
    }
    if (!parsed.root || parsed.root->body.size != 1) return FormulaError{field, 1, "one expression is wanted", std::nullopt, {}};
    const auto* ret = parsed.root->body.data[0]->as<Luau::AstStatReturn>();
    if (!ret || ret->list.size != 1) {
        std::optional<std::size_t> column;
        if (ret && ret->list.size > 1) column = column_in_formula(ret->list.data[1]->location);
        return FormulaError{field, column.value_or(1), "one value is wanted", std::nullopt, {}};
    }
    NameCheck names_used;
    parsed.root->visit(&names_used);
    if (names_used.bad)
        return FormulaError{field, column_in_formula(names_used.bad->first), "only s, L and math can be used", std::nullopt, {}};
    return std::nullopt;
}

FormulaText formula_text(const TrackFormula& formula) {
    return {formula.length, formula.by_radius, formula.curvature, formula.cant, formula.grade, formula.grade_start, formula.grade_end,
            formula.preset};
}

void set_formula_text(TrackFormula& formula, const FormulaText& text) {
    formula.length = text.length;
    formula.by_radius = text.by_radius;
    formula.curvature = text.curvature;
    formula.cant = text.cant;
    formula.grade = text.grade;
    formula.grade_start = text.grade_start;
    formula.grade_end = text.grade_end;
    formula.preset = text.preset;
}

// The integrated stretch of a formula, shared by every pair of grades at
// its ends when its grade has no formula (they are added as a straight
// line of grade, exactly).
struct FormulaCore {
    struct Step {
        double s = 0.0, h = 0.0;
        glm::dvec2 position{0.0};
        double heading = 0.0, height = 0.0;
        double k[3]{}, grade[3]{}, cant[3]{};
    };
    std::vector<Step> steps;
    std::vector<FormulaError> errors;
    double length = 0.0;
    int straight_side = 0;
    bool linear_grade = false;

    [[nodiscard]] FormulaPose pose_in(const Step& step, double t) const;
    [[nodiscard]] FormulaPose at(double s) const;
};

namespace {

std::shared_ptr<const FormulaCore> make_core(const FormulaText& formula) {
    auto core = std::make_shared<FormulaCore>();
    auto& errors_ = core->errors;
    core->linear_grade = trimmed(formula.grade).empty();
    Evaluator evaluator(formula, errors_);
    if (!evaluator.ok()) return core;
    const double length_ = evaluator.length();
    core->length = length_;
    const int count = (std::max)(1, static_cast<int>(std::ceil(length_ / base_step - 1e-9)));
    const double h = length_ / count;
    using Value = Evaluator::Value;
    std::vector<std::array<Value, 3>> pending; // accepted steps' values in order
    std::vector<std::pair<double, double>> spans;
    bool failed = false;
    // Halves [a, b] till Simpson's error of the heading and the height is
    // within the tolerances; the accepted halves go to `pending`.
    const auto refine = [&](auto&& self, const double a, const double b, const Value& va, const Value& vm, const Value& vb) -> void {
        if (failed) return;
        const double w = b - a;
        const auto q1 = evaluator.at(a + 0.25 * w);
        const auto q3 = q1 ? evaluator.at(a + 0.75 * w) : std::nullopt;
        if (!q1 || !q3) {
            failed = true;
            return;
        }
        const double whole_k = w / 6.0 * (va.k + 4.0 * vm.k + vb.k);
        const double halves_k = w / 12.0 * (va.k + 4.0 * q1->k + 2.0 * vm.k + 4.0 * q3->k + vb.k);
        const double whole_g = w / 6.0 * (va.grade + 4.0 * vm.grade + vb.grade);
        const double halves_g = w / 12.0 * (va.grade + 4.0 * q1->grade + 2.0 * vm.grade + 4.0 * q3->grade + vb.grade);
        const bool fine = std::abs(halves_k - whole_k) <= 15.0 * heading_tolerance && std::abs(halves_g - whole_g) <= 15.0 * height_tolerance;
        if (fine || w * 0.5 < min_step) {
            pending.push_back({va, *q1, vm});
            spans.emplace_back(a, 0.5 * w);
            pending.push_back({vm, *q3, vb});
            spans.emplace_back(a + 0.5 * w, 0.5 * w);
            if (pending.size() > max_steps) {
                errors_.push_back({FormulaField::curvature, std::nullopt, "the curve wants too many steps (does it wave wildly?)", a, {}});
                failed = true;
            }
            return;
        }
        const double m = a + 0.5 * w;
        self(self, a, m, va, *q1, vm);
        if (!failed) self(self, m, b, vm, *q3, vb);
    };
    auto previous = evaluator.at(0.0);
    for (int i = 0; i < count && previous && !failed; ++i) {
        const double a = i * h, b = i + 1 == count ? length_ : (i + 1) * h;
        const auto mid = evaluator.at(0.5 * (a + b));
        const auto end = mid ? evaluator.at(b) : std::nullopt;
        if (!mid || !end) {
            failed = true;
            break;
        }
        refine(refine, a, b, *previous, *mid, *end);
        previous = end;
    }
    if (!previous || failed || !errors_.empty()) {
        if (errors_.empty()) errors_.push_back({FormulaField::curvature, std::nullopt, "the formulas failed", std::nullopt, {}});
        return core;
    }
    // The steps, each one's start from the one before.
    auto& steps_ = core->steps;
    steps_.reserve(pending.size());
    double sharpest = 0.0;
    for (std::size_t i = 0; i < pending.size(); ++i) {
        FormulaCore::Step step;
        step.s = spans[i].first;
        step.h = spans[i].second;
        for (int j = 0; j < 3; ++j) {
            step.k[j] = pending[i][j].k;
            step.grade[j] = pending[i][j].grade;
            step.cant[j] = pending[i][j].cant;
            if (std::abs(step.k[j]) > std::abs(sharpest)) sharpest = step.k[j];
        }
        if (!steps_.empty()) {
            const auto end = core->pose_in(steps_.back(), 1.0);
            step.position = end.position;
            step.heading = end.heading;
            step.height = end.height;
        }
        steps_.push_back(step);
    }
    core->straight_side = sharpest > 0.0 ? 1 : sharpest < 0.0 ? -1 : 0;
    return core;
}

// The core's key: its formulas and length (the grades at the ends only
// when its grade is a formula... which then does not use them).
std::string core_key(const FormulaText& formula) {
    char exact[64];
    std::snprintf(exact, sizeof(exact), "%c|%a|", formula.by_radius ? 'R' : 'k', formula.length);
    std::string key = exact;
    for (const auto* text : {&formula.curvature, &formula.cant, &formula.grade}) {
        key += std::to_string(text->size()) + ':';
        key += *text;
    }
    return key;
}

const std::vector<FormulaError>& no_errors() {
    static const std::vector<FormulaError> none;
    return none;
}

} // namespace

FormulaPose FormulaCore::pose_in(const Step& step, const double t) const {
    const double x = std::clamp(t, 0.0, 1.0);
    FormulaPose pose;
    pose.curvature = quadratic(step.k[0], step.k[1], step.k[2], x);
    pose.heading = step.heading + step.h * quadratic_integral(step.k[0], step.k[1], step.k[2], x);
    pose.grade = quadratic(step.grade[0], step.grade[1], step.grade[2], x);
    pose.height = step.height + step.h * quadratic_integral(step.grade[0], step.grade[1], step.grade[2], x);
    pose.cant = quadratic(step.cant[0], step.cant[1], step.cant[2], x);
    // The plan: (sin, cos) of the heading over 0..x by Gauss-Legendre.
    glm::dvec2 sum{0.0};
    for (std::size_t i = 0; i < gl_x.size(); ++i) {
        const double u = gl_x[i] * x;
        const double heading = step.heading + step.h * quadratic_integral(step.k[0], step.k[1], step.k[2], u);
        sum += gl_w[i] * glm::dvec2(std::sin(heading), std::cos(heading));
    }
    pose.position = step.position + sum * (x * step.h);
    return pose;
}

FormulaPose FormulaCore::at(const double s) const {
    if (steps.empty()) return {};
    const double where = std::clamp(s, 0.0, length);
    auto it = std::upper_bound(steps.begin(), steps.end(), where, [](const double v, const Step& step) { return v < step.s; });
    if (it != steps.begin()) --it;
    return pose_in(*it, it->h > 0.0 ? (where - it->s) / it->h : 0.0);
}

FormulaShape::FormulaShape(const FormulaText& formula)
    : FormulaShape(make_core(formula), formula.grade_start, formula.grade_end) {}

FormulaShape::FormulaShape(std::shared_ptr<const FormulaCore> core, const double grade_start, const double grade_end)
    : core_(std::move(core)), g0_(grade_start / 1000.0), g1_(grade_end / 1000.0) {}

bool FormulaShape::ok() const noexcept { return core_ && core_->errors.empty() && !core_->steps.empty(); }

const std::vector<FormulaError>& FormulaShape::errors() const noexcept { return core_ ? core_->errors : no_errors(); }

double FormulaShape::length() const noexcept { return core_ ? core_->length : 0.0; }

std::size_t FormulaShape::steps() const noexcept { return core_ ? core_->steps.size() : 0; }

int FormulaShape::straight_side() const noexcept { return core_ ? core_->straight_side : 0; }

double FormulaShape::linear_grade(const double s) const noexcept {
    const double length = core_->length;
    return length > 0.0 ? g0_ + (g1_ - g0_) * std::clamp(s, 0.0, length) / length : g0_;
}

FormulaPose FormulaShape::at(const double s) const {
    if (!core_) return {};
    auto pose = core_->at(s);
    if (core_->linear_grade) {
        const double length = core_->length;
        const double x = std::clamp(s, 0.0, length);
        pose.grade += linear_grade(x);
        pose.height += g0_ * x + (length > 0.0 ? (g1_ - g0_) * x * x / (2.0 * length) : 0.0);
    }
    return pose;
}

std::vector<double> FormulaShape::breaks() const {
    std::vector<double> out;
    if (!core_) return out;
    for (const auto& step : core_->steps)
        if (step.h < 0.24 * base_step) out.push_back(step.s);
    return out;
}

std::vector<FormulaSpan> FormulaShape::spans() const {
    std::vector<FormulaSpan> out;
    if (!core_) return out;
    out.reserve(core_->steps.size());
    const bool linear = core_->linear_grade;
    for (const auto& step : core_->steps) {
        FormulaSpan span{step.s, step.h, {step.k[0], step.k[1], step.k[2]}, {step.grade[0], step.grade[1], step.grade[2]}};
        if (linear)
            for (int j = 0; j < 3; ++j) span.grade[j] += linear_grade(step.s + 0.5 * j * step.h);
        out.push_back(span);
    }
    return out;
}

std::string formula_error_message(const FormulaError& error) {
    std::string out;
    std::size_t next = 0;
    for (std::size_t i = 0; i < error.message.size(); ++i) {
        if (error.message.compare(i, 2, "%s") == 0) {
            out += next < error.arguments.size() ? error.arguments[next++] : std::string();
            ++i;
            continue;
        }
        out += error.message[i];
    }
    return out;
}

std::shared_ptr<const FormulaShape> formula_shape(const TrackFormula& formula) { return formula_shape(formula_text(formula)); }

namespace {

// The cores by their formulas (the expensive part) and the shapes by all
// their fields (a core and the grades at its ends): equal stretches share
// one, the same pointer while it is kept.
struct ShapeCache {
    std::mutex mutex;
    std::map<std::string, std::shared_ptr<const FormulaCore>> cores;
    std::deque<std::string> core_order;
    std::map<std::string, std::shared_ptr<const FormulaShape>> shapes;
    std::deque<std::string> shape_order;
};

ShapeCache& shape_cache() {
    static ShapeCache cache;
    return cache;
}

std::string shape_key(const FormulaText& formula) {
    char exact[64];
    std::snprintf(exact, sizeof(exact), "%a|%a|", formula.grade_start, formula.grade_end);
    return exact + core_key(formula);
}

// Under the cache's lock: the shape of a core there, kept.
std::shared_ptr<const FormulaShape> shape_of(ShapeCache& cache, const std::string& key, std::shared_ptr<const FormulaCore> core,
                                             const FormulaText& formula) {
    auto shape = std::make_shared<const FormulaShape>(std::move(core), formula.grade_start, formula.grade_end);
    cache.shapes.emplace(key, shape);
    cache.shape_order.push_back(key);
    while (cache.shape_order.size() > 256) {
        cache.shapes.erase(cache.shape_order.front());
        cache.shape_order.pop_front();
    }
    return shape;
}

} // namespace

std::shared_ptr<const FormulaShape> formula_shape_cached(const FormulaText& formula) {
    auto& cache = shape_cache();
    const auto key = shape_key(formula);
    const std::scoped_lock lock(cache.mutex);
    if (const auto it = cache.shapes.find(key); it != cache.shapes.end()) return it->second;
    const auto core = cache.cores.find(core_key(formula));
    if (core == cache.cores.end()) return nullptr;
    return shape_of(cache, key, core->second, formula);
}

std::shared_ptr<const FormulaShape> formula_shape(const FormulaText& formula) {
    if (auto ready = formula_shape_cached(formula)) return ready;
    auto core = make_core(formula);
    auto& cache = shape_cache();
    const auto key = shape_key(formula);
    const auto ckey = core_key(formula);
    const std::scoped_lock lock(cache.mutex);
    if (const auto it = cache.shapes.find(key); it != cache.shapes.end()) return it->second;
    if (const auto it = cache.cores.find(ckey); it != cache.cores.end()) {
        core = it->second;
    } else {
        cache.cores.emplace(ckey, core);
        cache.core_order.push_back(ckey);
        while (cache.core_order.size() > 128) {
            cache.cores.erase(cache.core_order.front());
            cache.core_order.pop_front();
        }
    }
    return shape_of(cache, key, std::move(core), formula);
}

TrackPose formula_pose(const FormulaShape& shape, const scene::Transform& transform, const double s) {
    const auto local = shape.at(s);
    const auto rotation = rotation_of(transform);
    TrackPose pose;
    pose.position = transform.position + rotation * glm::dvec3(local.position.x, local.height, local.position.y);
    const auto [heading, tilt] = heading_grade(rotation * glm::dvec3(std::sin(local.heading), 0.0, std::cos(local.heading)));
    pose.heading = heading;
    pose.grade = local.grade + tilt;
    pose.cant = local.cant;
    pose.curvature = local.curvature;
    return pose;
}

std::array<Connector, 2> formula_connectors(const FormulaShape& shape, const scene::Transform& transform) {
    const auto start = formula_pose(shape, transform, 0.0);
    const auto end = formula_pose(shape, transform, shape.length());
    return {Connector{start.position, wrap_angle(start.heading + std::numbers::pi), -start.grade, start.cant, -start.curvature},
            Connector{end.position, end.heading, end.grade, end.cant, end.curvature}};
}

formats::TrackCurve formula_curve(const FormulaShape& shape, const scene::Transform& transform, const double step) {
    if (!shape.ok()) return {};
    const double length = shape.length();
    std::vector<double> at;
    const double spacing = std::clamp(step, 0.05, 50.0);
    for (double s = 0.0; s < length; s += spacing) at.push_back(s);
    for (const double s : shape.breaks()) at.push_back(s);
    at.push_back(length);
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end(), [](const double a, const double b) { return std::abs(a - b) < 1e-6; }), at.end());
    return sampled_curve(at, [&](const double s) { return formula_pose(shape, transform, s); }, transform.position, shape.straight_side());
}

// Presets

const char* formula_preset_key(const FormulaPreset preset) noexcept {
    switch (preset) {
    case FormulaPreset::straight: return "straight";
    case FormulaPreset::arc: return "arc";
    case FormulaPreset::clothoid: return "clothoid";
    case FormulaPreset::bloss: return "bloss";
    case FormulaPreset::sine: return "sine";
    case FormulaPreset::whole_curve: return "whole_curve";
    case FormulaPreset::cant_linear: return "cant_linear";
    case FormulaPreset::cant_s: return "cant_s";
    }
    return "?";
}

const char* formula_preset_name(const FormulaPreset preset) noexcept {
    switch (preset) {
    case FormulaPreset::straight: return "A straight";
    case FormulaPreset::arc: return "An arc";
    case FormulaPreset::clothoid: return "A clothoid (curvature linear in s)";
    case FormulaPreset::bloss: return "Bloss's transition";
    case FormulaPreset::sine: return "The sine transition";
    case FormulaPreset::whole_curve: return "A whole curve: transition, arc, transition";
    case FormulaPreset::cant_linear: return "Cant run out in a straight line";
    case FormulaPreset::cant_s: return "Cant run out along an S";
    }
    return "?";
}

std::optional<FormulaPreset> formula_preset_of(const std::string_view key) noexcept {
    for (std::size_t i = 0; i < formula_preset_count; ++i) {
        const auto preset = static_cast<FormulaPreset>(i);
        if (key == formula_preset_key(preset)) return preset;
    }
    return std::nullopt;
}

void apply_preset(FormulaText& formula, const FormulaPreset preset, const PresetSettings& settings) {
    const double radius = std::clamp(std::abs(settings.radius), 1.0, 1e6);
    const std::string sign = settings.left ? "" : "-";
    const std::string r = number_text(radius);
    const std::string c = number_text(std::clamp(settings.cant, 0.0, max_cant));
    const double length = std::clamp(settings.length, 0.1, max_length);
    const double transition = std::clamp(settings.transition, 0.1, max_length);
    // A run-out from 0 to 1 along the stretch: t = s / L.
    const std::string bloss = "(3*(s/L)^2 - 2*(s/L)^3)";
    const std::string sine = "(s/L - math.sin(2*math.pi*s/L)/(2*math.pi))";
    formula.by_radius = false;
    switch (preset) {
    case FormulaPreset::straight:
        formula.length = length;
        formula.curvature = "0";
        formula.cant = "0";
        break;
    case FormulaPreset::arc:
        formula.length = length;
        formula.curvature = sign + "1/" + r;
        formula.cant = c;
        break;
    case FormulaPreset::clothoid:
        formula.length = transition;
        formula.curvature = sign + "s/L/" + r;
        formula.cant = c + "*s/L";
        break;
    case FormulaPreset::bloss:
        formula.length = transition;
        formula.curvature = sign + bloss + "/" + r;
        formula.cant = c + "*" + bloss;
        break;
    case FormulaPreset::sine:
        formula.length = transition;
        formula.curvature = sign + sine + "/" + r;
        formula.cant = c + "*" + sine;
        break;
    case FormulaPreset::whole_curve: {
        const double t = std::min(transition, length / 2.0);
        const std::string ts = number_text(t);
        formula.length = length;
        formula.curvature = "if s < " + ts + " then " + sign + "s/" + ts + "/" + r + " elseif s > L - " + ts + " then " + sign + "(L - s)/" + ts
                            + "/" + r + " else " + sign + "1/" + r;
        formula.cant = "if s < " + ts + " then " + c + "*s/" + ts + " elseif s > L - " + ts + " then " + c + "*(L - s)/" + ts + " else " + c;
        break;
    }
    case FormulaPreset::cant_linear: formula.cant = c + "*s/L"; break;
    case FormulaPreset::cant_s: formula.cant = c + "*" + bloss; break;
    }
    formula.preset = formula_preset_key(preset);
}

// To an alignment

namespace {

// Runs of a quantity linear in s (each step's three values on a line, the
// next going on along it): their starts, ends and values there. A step
// shorter than a centimetre whose values are off a line holds a jump: left
// out, the runs either side of it apart. A longer one: nullopt.
struct Run {
    double a = 0.0, b = 0.0;
    double va = 0.0, vb = 0.0;
    [[nodiscard]] double slope() const { return b > a ? (vb - va) / (b - a) : 0.0; }
};

std::optional<std::vector<Run>> linear_runs(const std::vector<FormulaSpan>& spans, const bool grade, const double tolerance) {
    std::vector<Run> runs;
    bool jump = false;
    for (const auto& span : spans) {
        const auto& v = grade ? span.grade : span.k;
        if (std::abs(v[1] - 0.5 * (v[0] + v[2])) > tolerance) {
            if (span.h < 0.01) {
                jump = true;
                continue;
            }
            return std::nullopt;
        }
        const Run run{span.s, span.s + span.h, v[0], v[2]};
        if (!runs.empty() && !jump) {
            auto& last = runs.back();
            const double on_line = last.va + last.slope() * (run.b - last.a);
            if (std::abs(last.vb - run.va) <= tolerance && std::abs(on_line - run.vb) <= tolerance) {
                last.b = run.b;
                last.vb = run.vb;
                continue;
            }
        }
        runs.push_back(run);
        jump = false;
    }
    return runs;
}

} // namespace

FormulaAlignment formula_to_alignment(const FormulaShape& shape) {
    FormulaAlignment out;
    if (!shape.ok()) {
        out.error = "the formulas have mistakes";
        return out;
    }
    const auto spans = shape.spans();
    const double length = shape.length();
    constexpr double k_tolerance = 1e-8; // 1/m
    const auto curvature_runs = linear_runs(spans, false, k_tolerance);
    if (!curvature_runs) {
        out.error = "its curvature is not straights, arcs and clothoids";
        return out;
    }
    // The curves: from where the curvature leaves 0 to where it is 0 again
    // (or the ends), each an optional clothoid in from 0, an arc, an
    // optional clothoid out to 0.
    const auto zero = [](const double k) { return std::abs(k) <= 1e-7; };
    const auto same = [](const double a, const double b) { return std::abs(a - b) <= 1e-7; };
    const auto straight = [&](const Run& r) { return zero(r.va) && zero(r.vb); };
    const auto arc = [&](const Run& r) { return !zero(r.va) && same(r.va, r.vb); };
    struct Curve {
        double start = 0.0, end = 0.0;
        double transition_in = 0.0, transition_out = 0.0;
        double k = 0.0;
    };
    std::vector<Curve> curves;
    const auto& runs = *curvature_runs;
    for (std::size_t i = 0; i < runs.size();) {
        if (straight(runs[i])) {
            ++i;
            continue;
        }
        Curve curve;
        curve.start = runs[i].a;
        if (!arc(runs[i])) {
            if (!zero(runs[i].va)) {
                out.error = "a curve starts in the middle of a transition";
                return out;
            }
            curve.transition_in = runs[i].b - runs[i].a;
            curve.k = runs[i].vb;
            ++i;
        }
        if (i < runs.size() && arc(runs[i]) && (curve.transition_in == 0.0 || same(runs[i].va, curve.k))) {
            curve.k = runs[i].va;
            ++i;
        }
        if (i < runs.size() && !straight(runs[i]) && !arc(runs[i]) && zero(runs[i].vb) && same(runs[i].va, curve.k)) {
            curve.transition_out = runs[i].b - runs[i].a;
            ++i;
        }
        curve.end = runs[i - 1].b;
        curves.push_back(curve);
    }
    // The points: the start, each curve's intersection of its tangents, the end.
    const auto start = shape.at(0.0);
    out.points.push_back({start.position, 0.0, 0.0, 0.0, 0.0f});
    for (const auto& curve : curves) {
        const auto a = shape.at(curve.start), b = shape.at(curve.end);
        const glm::dvec2 da = ahead(a.heading), db = ahead(b.heading);
        const double cross = da.x * db.y - da.y * db.x;
        if (std::abs(cross) < 1e-9) {
            out.error = "a curve turns by nothing, or right round";
            return out;
        }
        // a + t da = b - u db
        const glm::dvec2 d = b.position - a.position;
        const double t = (d.x * db.y - d.y * db.x) / cross;
        AlignmentPoint point;
        point.position = a.position + t * da;
        point.radius = 1.0 / std::abs(curve.k);
        point.transition_in = curve.transition_in;
        point.transition_out = curve.transition_out;
        // The arc's cant (where it has none, where the transitions meet).
        const double arc_start = curve.start + curve.transition_in, arc_end = curve.end - curve.transition_out;
        point.cant = static_cast<float>(std::abs(shape.at(arc_end > arc_start ? 0.5 * (arc_start + arc_end) : arc_start).cant));
        out.points.push_back(point);
    }
    const auto end = shape.at(length);
    out.points.push_back({end.position, 0.0, 0.0, 0.0, 0.0f});
    // The profile: straight grades, vertical curves where the grade runs
    // linearly (centred on their intersection).
    const auto grade_runs = linear_runs(spans, true, 1e-9);
    if (!grade_runs) {
        out.error = "its grade is not straight grades and vertical curves";
        return out;
    }
    out.profile.push_back({0.0, 0.0, 0.0});
    const Run* before = nullptr;
    for (const auto& run : *grade_runs) {
        const double change = run.vb - run.va;
        if (std::abs(change) <= 1e-9) {
            // A grade's sharp change: a point there.
            if (before && std::abs(before->vb - run.va) > 1e-9 && run.a > 0.0) out.profile.push_back({run.a, shape.at(run.a).height, 0.0});
            before = &run;
            continue;
        }
        const double w = run.b - run.a;
        const double height = shape.at(run.a).height + run.va * w * 0.5;
        out.profile.push_back({run.a + 0.5 * w, height, w / std::abs(change)});
        before = &run;
    }
    out.profile.push_back({length, end.height, 0.0});
    // Checked against the formula's line.
    TrackAlignment alignment;
    alignment.points = out.points;
    alignment.profile = out.profile;
    const AlignmentShape made(alignment);
    if (!made.plan.issues.empty()) {
        out.error = "the alignment made of it has issues";
        return out;
    }
    if (std::abs(made.plan.length - length) > 1e-3) {
        out.error = "the alignment made of it is not as long";
        out.deviation = std::abs(made.plan.length - length);
        return out;
    }
    double worst = 0.0, worst_cant = 0.0;
    const int samples = (std::max)(2, static_cast<int>(std::ceil(length / 0.5)));
    for (int i = 0; i <= samples; ++i) {
        const double s = length * i / samples;
        const auto f = shape.at(s);
        const auto p = made.plan.at(s);
        const double h = made.profile.height(s);
        worst = (std::max)(worst, glm::length(glm::dvec3(f.position.x - p.position.x, f.height - h, f.position.y - p.position.y)));
        worst_cant = (std::max)(worst_cant, std::abs(std::abs(f.cant) - std::abs(made.plan.cant(s))));
    }
    out.deviation = worst;
    if (worst > 1e-3) {
        out.error = "the alignment made of it is not within a millimetre of it";
        return out;
    }
    if (worst_cant > 1.0) {
        out.error = "its cant does not run out along the transitions in straight lines";
        return out;
    }
    return out;
}

} // namespace openrts::track
