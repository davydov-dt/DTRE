// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

// All that a signal head can show (include/openrts/simulation/signal_outcomes.hpp).

#include <openrts/simulation/signal_outcomes.hpp>

#include "signal_machine.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace openrts::simulation {

namespace {

using formats::SignalBuiltin;
using formats::SignalOperandKind;

constexpr int strongest = static_cast<int>(formats::SignalAspect::clear_2);
constexpr std::size_t runs_limit = 200000; // a type's; the installed routes' take some hundreds

// One thing the script asked, and the answers there are to it: the last question's are gone through first.
struct Question {
    SignalBuiltin builtin = SignalBuiltin::none; // none: the head's `enabled`
    std::array<float, 8> arguments{};
    std::size_t count = 0;
    int answer = 0, last = 0;
};

std::pair<int, float> table_entry(const formats::SignalType& type, const int aspect) {
    for (const auto& entry : type.aspects) {
        if (static_cast<int>(entry.aspect) != aspect) continue;
        const bool there = entry.draw_state_index >= 0 && static_cast<std::size_t>(entry.draw_state_index) < type.draw_states.size();
        return {there ? static_cast<int>(type.draw_states[static_cast<std::size_t>(entry.draw_state_index)].index) : -1, entry.speed};
    }
    return {-1, -1.0f};
}

struct Explorer {
    const formats::SignalType& type;
    std::uint32_t features;
    std::vector<Question> asked;

    int answer(const SignalBuiltin builtin, const float* arguments, const std::size_t count) {
        for (const auto& q : asked)
            if (q.builtin == builtin && q.count == count && std::equal(arguments, arguments + count, q.arguments.begin())) return q.answer;
        Question q;
        q.builtin = builtin;
        q.count = count;
        std::copy(arguments, arguments + count, q.arguments.begin());
        switch (builtin) {
        case SignalBuiltin::block_state: q.last = 2; break;
        case SignalBuiltin::next_sig_lr:
        case SignalBuiltin::next_sig_mr: {
            // The weakest of the next signal's heads is no stronger than the strongest.
            const bool weakest = builtin == SignalBuiltin::next_sig_mr;
            q.last = strongest;
            for (const auto& other : asked) {
                if (other.builtin != (weakest ? SignalBuiltin::next_sig_lr : SignalBuiltin::next_sig_mr) || other.count != count ||
                    !std::equal(arguments, arguments + count, other.arguments.begin()))
                    continue;
                if (weakest) q.last = other.answer;
                else q.answer = other.answer;
            }
            break;
        }
        case SignalBuiltin::dist_multi_sig_mr:
        case SignalBuiltin::this_sig_mr: q.last = strongest; break;
        case SignalBuiltin::this_sig_lr:
            q.answer = -1;
            q.last = strongest;
            break;
        default: q.last = 1; break; // `enabled`, route_set
        }
        asked.push_back(q);
        return q.answer;
    }
    // The next set of answers; false: all were tried.
    bool next() {
        while (!asked.empty() && asked.back().answer >= asked.back().last) asked.pop_back();
        if (asked.empty()) return false;
        ++asked.back().answer;
        return true;
    }
};

void add(std::vector<SignalOutcome>& to, const SignalOutcome& one) {
    const auto found = std::find_if(to.begin(), to.end(), [&](const SignalOutcome& o) { return o.aspect == one.aspect && o.draw_state == one.draw_state; });
    if (found == to.end()) {
        to.push_back(one);
        return;
    }
    if (one.by_table) return;
    if (one.speed >= 0.0f && (found->speed < 0.0f || one.speed < found->speed)) found->speed = one.speed;
    found->way = found->way || one.way;
    found->no_way = found->no_way || one.no_way;
}

} // namespace

std::vector<SignalOutcome> signal_outcomes(const formats::SignalType& type, const formats::SignalScript* script, const std::uint32_t features) {
    std::vector<SignalOutcome> out;
    if (script && script->ok()) {
        Explorer explorer{type, features, {}};
        for (std::size_t run = 0; run < runs_limit; ++run) {
            float state = 0.0f, draw = -1.0f, enabled = 0.0f, mode = 0.0f, speed = -1.0f;
            std::vector<float> locals(script->locals.size(), 0.0f);
            float registers[16]{};
            float arguments[8]{};
            std::size_t argument_count = 0;
            bool way = false, asked_way = false;
            const auto operand = [&](const formats::SignalOperand& o, float& immediate) -> float& {
                switch (o.kind) {
                case SignalOperandKind::local:
                    if (o.index < locals.size()) return locals[o.index];
                    break;
                case SignalOperandKind::head:
                    if (o.index == static_cast<std::uint32_t>(formats::SignalHeadField::state)) return state;
                    if (o.index == static_cast<std::uint32_t>(formats::SignalHeadField::draw_state)) return draw;
                    if (o.index == static_cast<std::uint32_t>(formats::SignalHeadField::signal_mode)) return mode;
                    if (o.index == static_cast<std::uint32_t>(formats::SignalHeadField::enabled)) {
                        enabled = static_cast<float>(explorer.answer(SignalBuiltin::none, arguments, 0));
                        return enabled;
                    }
                    break;
                case SignalOperandKind::immediate: immediate = o.value; return immediate;
                case SignalOperandKind::reg:
                    if (o.index < 16) return registers[o.index];
                    break;
                default: break;
                }
                immediate = 0.0f;
                return immediate;
            };
            const auto call = [&](const SignalBuiltin builtin) -> float {
                if (builtin == SignalBuiltin::def_draw_state) {
                    const auto [found, its_speed] = table_entry(type, static_cast<int>(static_cast<std::int64_t>(arguments[0])));
                    if (found < 0) return 0.0f;
                    speed = its_speed;
                    return static_cast<float>(found);
                }
                if (builtin == SignalBuiltin::sig_feature) {
                    const auto n = static_cast<int>(static_cast<std::int64_t>(arguments[0]));
                    if (n >= 32) return n == 32 ? ((features & 0x10u) ? 1.0f : 0.0f) : n == 33 ? ((features & 0x20u) ? 1.0f : 0.0f) : 1.0f;
                    const auto bit = n + 5;
                    return bit >= 0 && bit < 32 && (features & (1u << bit)) ? 1.0f : 0.0f;
                }
                if (builtin == SignalBuiltin::none) return 0.0f;
                const auto answer = explorer.answer(builtin, arguments, argument_count);
                if (builtin == SignalBuiltin::route_set) {
                    asked_way = true;
                    way = way || answer != 0;
                }
                return static_cast<float>(answer);
            };
            const auto nothing = [](const formats::SignalOperand&) {};
            run_signal_code(script->code, registers, arguments, argument_count, operand, call, nothing, nothing);
            if (draw >= 0.0f) {
                add(out, {.aspect = std::clamp(static_cast<int>(static_cast<std::int64_t>(state)), 0, 9), .draw_state = static_cast<int>(static_cast<std::int64_t>(draw)),
                          .speed = speed, .way = way || !asked_way, .no_way = !way});
            }
            if (!explorer.next()) break;
        }
    }
    for (const auto& entry : type.aspects) {
        const auto [draw, speed] = table_entry(type, static_cast<int>(entry.aspect));
        if (draw >= 0) add(out, {.aspect = static_cast<int>(entry.aspect), .draw_state = draw, .speed = speed, .way = true, .no_way = true, .by_table = true});
    }
    return out;
}

} // namespace openrts::simulation
