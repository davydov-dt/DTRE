// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <string_view>

// RTS network package ids with openRTS's names for them
// (docs/reverse/multiplayer-protocol.md, "Package names"; RTS has none).
namespace openrts::net {

enum class Package : std::uint16_t {
    // Session and service.
    login = 0x4600,
    console_login = 0x4500,
    console_login_reply = 0x4501,
    console_wait_admin = 0x4502,
    console_loading = 0x4503,
    snapshot = 0x4608,
    nick_busy = 0x4701,
    not_admitted = 0x4702,
    snapshot_again = 0x4703,
    not_a_login = 0x4704,
    bad_version = 0x4705,
    flooding = 0x4706,
    // openRTS's own: a dispatcher console's password missing or wrong (only
    // to 0x4500, which no RTS program sends to openRTS's server).
    wrong_password = 0x4707,
    drop_receive = 0x47FD,
    drop_short = 0x47FE,
    drop_bad = 0x47FF,
    message = 0x4611,
    server_down = 0x4612,
    pause = 0x4616,
    server_message = 0x4643,
    host_mark = 0x4630,
    user = 0x462E,
    player_pos = 0x462D,
    node_hello = 0x1700,
    node_text = 0x1701,
    // World.
    time = 0x460D,
    junctions = 0x4609,
    junction = 0x460A,
    junction_request = 0x4642,
    signals = 0x460B,
    signal_head = 0x460C,
    signal_control = 0x4618,
    weather_area = 0x4634,
    weather_values = 0x4635,
    object_state = 0x461D,
    object_sound = 0x463F,
    track_object_value = 0x464B,
    track_object_byte = 0x464C,
    track_object_word = 0x464D,
    track_object_list = 0x464E,
    // Electrification.
    piece_supply = 0x4645,
    substation = 0x4646,
    section_source = 0x4647,
    phase_voltages = 0x4648,
    substation_load = 0x4649,
    // Trains.
    train_add = 0x4607,
    train_cars = 0x460E, // inside train_add; uncouple on its own
    train_car = 0x460F,  // inside train_cars; couple on its own
    train_pos = 0x4603,
    car_pos = 0x4604,
    train_pos_forced = 0x462F,
    train_info = 0x4605,
    train_stands = 0x4606,
    train_remove = 0x4602,
    train_assign = 0x4601,
    helper_assign = 0x461E,
    train_id = 0x4610,
    train_brakes = 0x4613,
    train_speed = 0x4508,
    route_left = 0x4619,
    train_names = 0x461A,
    train_wake = 0x4641,
    derail = 0x4636,
    derailed_car = 0x4638,
    rerail = 0x4637,
    car_cargo = 0x461C,
    uncouple = 0x460E,
    couple = 0x460F,
    joint_action = 0x461B,
    car_action = 0x4640,
    seat_player = 0x4633,
    // Other players' trains.
    car_light = 0x4617,
    car_state = 0x463C,
    sound_trigger = 0x4639,
    sound_values = 0x463D,
    sound_state = 0x463A,
    sound_stream = 0x463B,
    state_request = 0x4623,
    // Helpers.
    helper_link = 0x461F,
    train_stream = 0x4620,
    car_stream = 0x4621,
    engine_stream = 0x4628,
    electric_stream = 0x4629,
    diesel_stream = 0x462A,
    cab_control = 0x4622,
    cab_state = 0x4624,
    dll_state = 0x4625,
    cab_controls = 0x4626,
    cab_display = 0x4631,
    aux_library_state = 0x463E,
    cab_drag = 0x4632,
    // Consoles.
    console_pause = 0x4504,
    train_go = 0x4505,
    train_reverse = 0x4506,
    train_allow_coupling = 0x4509,
    train_add_reply = 0x4507,
    event_line = 0x450A,
    route_segment = 0x450B,
    route_segment_reply = 0x450C,
    route_segment_cancel = 0x450D,
    route_segment_state = 0x450E,
    // Situation files.
    situation_user = 0x4614,
    situation_route = 0x4615,
    // openRTS's own, between its server and its dispatcher console (no RTS
    // program has them; docs/server.md, "The dispatcher console").
    console_command = 0x45F0, // console -> server: a command line, as typed at the server
    console_reply = 0x45F1,   // server -> console: what it printed
    console_state = 0x45F2,   // server -> consoles: the players and the trains with their owners
    console_place = 0x45F3,   // console -> server: a consist's cars to put on the track
    console_next = 0x45F8,       // console -> server: the station routes a train can take next (net::ConsoleNextAsk)
    console_next_reply = 0x45F9, // server -> console: those routes (net::ConsoleNext)
    console_route = 0x45ED,       // console -> server: a route set on the map, as the server's own (net::ConsoleRouteAsk)
    console_route_reply = 0x45EC, // server -> console: its way, or the answer to setting it (net::ConsoleRouteAnswer)
    openrts_weather = 0x45FA,    // server -> openRTS players and consoles: the game's weather (net::OpenrtsWeather)
    openrts_clock = 0x45EF,      // server -> openRTS players and consoles: the clock's pace and the season (net::OpenrtsClock)
    // server -> openRTS players and consoles: how hard the rain and snow
    // fall, the wind (net::OpenrtsWeatherEffects, 2026-12-20).
    openrts_weather_effects = 0x45D8,
    // server -> a player of a user-hosted room: the dispatcher powers it
    // gives him (net::OpenrtsHostRights): the host's or an assistant host's.
    openrts_host_rights = 0x45FF,
    openrts_train_state = 0x45FB, // owner <-> server: a train's own state (air, switches, DLLs), in parts (net::TrainStatePart)
    openrts_doors = 0x45FC,       // owner -> server -> openRTS players and consoles: the passenger doors open (net::OpenrtsDoors)
    openrts_cab_doors = 0x45FD,   // engineer / helper -> server -> the others on the train: a cab's doors (net::OpenrtsCabDoors)
    openrts_car_action = 0x45FE,  // a player -> server -> the openRTS players: a car menu item done (net::OpenrtsCarAction)
    openrts_train_motion = 0x45EE, // owner -> server -> openRTS players: a train's motion 10 times a second (net::OpenrtsMotion)
    openrts_udp_offer = 0x45EB,
    // owner -> server -> consoles: its train passed a signal at danger: u32
    // train, u32 the head's TDB item, u8 the aspect (2026-11-28).
    openrts_signal_passed = 0x45E9,
    // owner -> server -> openRTS players with the feature, within 3 km: a
    // car's lights and looping sounds as a whole (net::OpenrtsCarView,
    // 2026-11-29).
    openrts_car_view = 0x45E8,
    // server -> consoles: each train's head and way (net::ConsoleHead).
    openrts_console_heads = 0x45E7,
    // server -> consoles: the routes by signals waiting for their junctions
    // (net::ConsoleWaitingRoute).
    openrts_console_waiting = 0x45E6,
    // engineer -> server -> his helpers on that train: its cars as his
    // simulation has them, for the helpers' F5 (net::OpenrtsHelperCars, 0.53.1).
    openrts_helper_cars = 0x45E5,
    // Our double traction, kept while the v0.54 owners' model is the rule:
    // a driver's seat in a coupled train and his controls to its owner.
    openrts_driver_seat = 0x4627,
    openrts_driver_control = 0x45EA,
    // Coupling two players' trains: server -> a train's owner, hand its
    // cars over (net::HandoverAsk); the owner -> server -> their new owner,
    // their state in parts (net::HandoverPart). 2026-11-30.
    openrts_handover_ask = 0x45E4,
    openrts_handover = 0x45E3,
    // server -> consoles: the routes given up with their train approaching,
    // their junctions still held (approach locking; net::ConsoleWaitingRoute's
    // layout: `why` the junctions held, `waited` the seconds left). 2026-12-03.
    openrts_console_releasing = 0x45E2,
    // server -> consoles: the routes without a train (the ДСП console's
    // step 4а, net::ConsoleFreeRoute). 2026-12-03.
    openrts_console_free_routes = 0x45E1,
    // server -> consoles: why the queue's segments wait (the ДСП console's
    // queue, net::ConsoleSegmentWait). 2026-12-05.
    openrts_console_segment_waits = 0x45E0,
    // Chat and voice between openRTS players and dispatchers (net/voice.hpp,
    // 2026-12-06): both ways through the server.
    openrts_chat = 0x45DF,
    openrts_voice = 0x45DE,
    // A train pushing another computer's (the pusher, 2026-12-07): the
    // pusher's openRTS -> server -> the pushed train's owner, or on the
    // train the server runs. u32 the pushed train, u32 the uid of its end
    // car pushed at, f32 the force (N) over the last tenth of a second; 10
    // times a second while pushing (simulation::ContactResult::push).
    openrts_push = 0x45DD,
    // server -> consoles: a train took an approach section of a station
    // (net::ConsoleApproach, 2026-12-10): the dispatcher's bell.
    openrts_console_approach = 0x45DC,
    // A dispatcher's radio zone (net::RadioZone, 2026-12-12): his console ->
    // server; every dispatcher's, server -> consoles.
    openrts_radio_zone = 0x45DB,
    openrts_radio_zones = 0x45DA,
    // server -> a train's owner's openRTS: u32 the train; its own state
    // (0x45FB) wanted now, not in up to 30 s (a train lifted off the track,
    // 2026-12-12). An older openRTS leaves it; the server then takes the
    // last it has.
    openrts_state_ask = 0x45D9,
    // server -> console, just before its console_next_reply: which of the
    // station routes in it stand set already, those standing one after
    // another ahead of the train and the routes on from there
    // (net::encode_console_standing, 2026-12-27).
    openrts_console_standing = 0x45D7,
    // Between openRTS's server and openRTS players (docs/net.md, "Players
    // and helpers"); a player sends them only after the server's hello.
    openrts_hello = 0x45F4,   // player -> server after the snapshot, the server's answer back: both are openRTS
    helper = 0x45F5,          // asking, answering and the helpers' news (net::HelperNote)
    helper_cab = 0x45F6,      // engineer -> server -> his helpers: a cab as his DLLs show it
    helper_input = 0x45F7,    // helper -> server -> the engineer: a control worked, the car he is in
};

[[nodiscard]] constexpr std::uint16_t id(const Package package) noexcept { return static_cast<std::uint16_t>(package); }

// The name of a package id; `parent` is the package it is nested in (0 at
// the top), which tells train_cars / train_car from uncouple / couple.
// Unknown ids give an empty view.
[[nodiscard]] std::string_view package_name(std::uint16_t id, std::uint16_t parent = 0) noexcept;

} // namespace openrts::net
