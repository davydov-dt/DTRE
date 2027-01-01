// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The RTS signal scripts' machine (docs/reverse/signals.md, "Compiler, VM and evaluation in detail"): the
// instructions alone. What a head's fields and locals are, what the built-ins answer, is the caller's: the
// route's own run (signals.cpp) and the table of all a type can show (signal_outcomes.cpp).

#include <openrts/formats/signal_script.hpp>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

namespace openrts::simulation {

// `operand(o, immediate)`: where the operand's value is kept (an immediate one in `immediate`);
// `call(builtin)`: the built-in's answer to `arguments`; `read(o)`, `write(o)`: told of each operand first.
template <class Operand, class Call, class Read, class Write>
void run_signal_code(const std::vector<formats::SignalInstruction>& code, float (&registers)[16], float (&arguments)[8], std::size_t& argument_count,
                     Operand&& operand, Call&& call, Read&& read, Write&& write) {
    using Op = formats::SignalOp;
    float immediate_a{};
    float immediate_b{};
    for (std::size_t pc = 0, guard = 0; pc < code.size() && guard < 100000; ++guard) {
        const formats::SignalInstruction& in = code[pc];
        switch (in.op) {
        case Op::mov:
            read(in.b);
            write(in.a);
            break;
        case Op::call:
            write(in.a);
            break;
        case Op::jmp:
        case Op::jz:
        case Op::ret:
            break;
        default:
            read(in.a);
            read(in.b);
            write(in.a);
            break;
        }
        auto& a = operand(in.a, immediate_a);
        const auto truncated = [](float v) { return static_cast<std::int64_t>(v); };
        switch (in.op) {
        case Op::mov: a = operand(in.b, immediate_b); break;
        case Op::call: a = call(in.builtin); argument_count = 0; break;
        case Op::push:
            if (argument_count < std::size(arguments)) arguments[argument_count++] = a;
            break;
        case Op::jmp: pc = in.target; continue;
        case Op::jz:
            if (registers[0] == 0.0f) {
                pc = in.target;
                continue;
            }
            break;
        case Op::cmpe: a = truncated(a) == truncated(operand(in.b, immediate_b)) ? 1.0f : 0.0f; break;
        case Op::cmpne: a = truncated(a) == truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case Op::cmpg: a = truncated(a) <= truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case Op::cmpge: a = truncated(a) < truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case Op::cmpl: a = truncated(a) >= truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case Op::cmple: a = truncated(a) > truncated(operand(in.b, immediate_b)) ? 0.0f : 1.0f; break;
        case Op::cmpef: a = a == operand(in.b, immediate_b) ? 1.0f : 0.0f; break;
        case Op::cmpnef: a = a == operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case Op::cmpgf: a = a <= operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case Op::cmpgef: a = a < operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case Op::cmplf: a = a >= operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case Op::cmplef: a = a > operand(in.b, immediate_b) ? 0.0f : 1.0f; break;
        case Op::op_and: a = (a == 0.0f || operand(in.b, immediate_b) == 0.0f) ? 0.0f : 1.0f; break;
        case Op::op_or: a = (a == 0.0f && operand(in.b, immediate_b) == 0.0f) ? 0.0f : 1.0f; break;
        case Op::op_xor: a = truncated(operand(in.b, immediate_b)) != truncated(a) ? 1.0f : 0.0f; break;
        case Op::op_not: a = a == 0.0f ? 1.0f : 0.0f; break;
        case Op::neg: a = -a; break;
        case Op::round:
            if (a != 0.0f) {
                const auto whole = truncated(a);
                a = static_cast<float>(a - static_cast<float>(whole) < 0.5f ? whole : whole + 1);
            }
            break;
        case Op::ret: pc = code.size(); continue;
        }
        ++pc;
    }
}

} // namespace openrts::simulation
