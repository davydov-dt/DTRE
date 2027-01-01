// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The car menu's items at a coupling (RTS's car menu, 0x463F84): what each
// does to the joint's hoses, EP cable, end cocks, cables and coupler locks.
// The game's menu (TrainView::do_car_menu_item) and the server, for the
// trains it runs, change a joint alike (testers 2026-12-23: in a network
// game the hoses and the EP cable joined came apart again within a second
// or two and the menu's labels at a coupling did not change, as the server
// left its own run's joint as it was).
#include <openrts/simulation/train.hpp>

#include <cstddef>

namespace openrts::simulation {

// The menu's items (its ids, TrainView::car_menu_items).
namespace joint_item {
inline constexpr int uncouple = 1;
inline constexpr int pipe_off = 2, pipe_on = 3;         // the brake pipe's hoses
inline constexpr int charging_off = 4, charging_on = 5; // the second (charging) pipe's hoses
inline constexpr int ep_off = 6, ep_on = 7;             // the ЭПТ's cable
inline constexpr int cocks_shut = 8, cocks_open = 9;    // the end cocks
inline constexpr int sme_on = 10, sme_off = 11;         // the multiple-unit (SME) cable
inline constexpr int hv_on = 12, hv_off = 13;           // the high-voltage bus
inline constexpr int lock_shut = 14, lock_open = 15;    // the coupler held open (it only pushes)
inline constexpr int couple_standing = 16;
inline constexpr int repair = 17;
inline constexpr int cock_test = 18; // the end cock open for end_cock_test_seconds, then shut
} // namespace joint_item

// The pipe's continuity check (Т07): the end cock open so long (the norm
// 8-10 s; testers 2026-12-05: at 7 the head's fall did not show, 0.1 of 0.22).
inline constexpr float end_cock_test_seconds = 10.0f;
// A broken coupling fixed in this long (0x424488 counts it down).
inline constexpr float coupling_repair_seconds = 120.0f;

// The joint at car `car`'s `front` end (with the car ahead) or rear end
// (with the car behind) as item `item` leaves it: the hoses, the EP cable
// and the cables only where there is a car on the other side, the end cocks
// and the coupler's lock at a free end too. False for an item that is not
// one of these (uncoupling, coupling, the repair, the test: the caller's,
// as they cut, join or take time) or a joint that does not offer it.
bool apply_joint_item(Train& train, std::size_t car, bool front, int item);

} // namespace openrts::simulation
