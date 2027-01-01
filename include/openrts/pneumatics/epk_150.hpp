// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The breakaway valve of the ЭПК 150 built of the network's parts (Krylov,
// «Автоматические тормоза подвижного состава», 1983, pp. 228-230, its stand
// pp. 306-307, figs. 190-192): the cuffed piston 3 whose seal stands on the
// seat of the wide channel Ат, the brake pipe under it and, through its
// hole М, over it as well, spring 4 over it. Not tripped, the air over it
// and the spring hold it down. Tripped, valve 7 lets the air over it out:
// the pipe lifts it and goes out past the seat, until the pipe is down to
// about 0.15 MPa and the spring seats it again. What trips it (the magnet,
// the whistle and its chambers) is the owner's.

#include <openrts/pneumatics/network.hpp>
#include <openrts/pneumatics/units.hpp>

namespace openrts::pneumatics {

struct Epk150Def {
    double piston = 51.0 * millimetre; // its cuff's sleeve
    double stroke = 7.5 * millimetre;  // 6-9 mm
    double closing = 1.5;              // kgf/cm², the pipe's pressure spring 4 seats it at
    double spring_rate = 6000.0;       // N/m, spring 4
    double friction = 10.0;            // N, the cuff's
    double damping = 200.0;            // N·s/m
    double chamber = 0.05 * litre;     // over the piston
    OrificeDef hole = OrificeDef::bore(0.8 * millimetre, 0.7);  // М
    OrificeDef valve = OrificeDef::bore(5.0 * millimetre, 0.7); // valve 7
    double seat = 25.0 * millimetre;
    double port = 18.5 * millimetre;   // the channel, the seat round its nut and the outlet in series
};

struct Epk150 {
    NodeId chamber{};
    PistonId breakaway{};
    LinkId hole{}, valve{}, exhaust{};
};

// On the brake pipe's branch, seated, the air over its piston the pipe's.
Epk150 add_epk_150(Network& net, NodeId pipe, NodeId air, const Epk150Def& def);

inline void set_tripped(Network& net, const Epk150& e, const bool tripped) { net.set_opening(e.valve, tripped ? 1.0 : 0.0); }

} // namespace openrts::pneumatics
