// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "desks.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <system_error>

#include "ui_text.hpp"
#include "viewer_state.hpp"

namespace openrts::viewer {

Desks::Desks() : file_(user_data_directory() / "control_desks.json5") {
    std::ifstream in(file_, std::ios::binary);
    if (in) {
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        in.close();
        std::string error;
        if (!controls_.load(text, known_, error)) {
            // Kept beside: an assignment made now does not write over it.
            problem_ = trf("control_desks.json5 is not read: %s", error.c_str());
            std::cerr << problem_ << std::endl;
            std::error_code ignored;
            auto aside = file_;
            aside += ".bad";
            std::filesystem::copy_file(file_, aside, std::filesystem::copy_options::overwrite_existing, ignored);
        }
    }
    // OPENRTS_TEST_DESK_WINDOW=<a control's name> (automated runs): the window open on it.
    if (const char* test = std::getenv("OPENRTS_TEST_DESK_WINDOW")) {
        open_ = true;
        selected_ = test;
    }
    if (const auto port = remembered("cab_api_port")) api_port_ = std::clamp(std::atoi(port->c_str()), 1024, 65535);
    // OPENRTS_TEST_CAB_API=<port> (automated runs): on for this run.
    if (const char* test = std::getenv("OPENRTS_TEST_CAB_API")) {
        api_port_ = std::atoi(test);
        open_port();
    } else if (remembered("cab_api").value_or("0") == "1") {
        open_port();
    }
}

Desks::~Desks() = default;

void Desks::save() {
    if (remembered_frozen()) return;
    if (source_ && !script_) known_ = known_desks(*source_);
    const auto fresh = std::filesystem::path(file_).concat(".new");
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out << controls_.save(known_);
        if (!out.flush()) {
            problem_ = tr("control_desks.json5 is not written");
            return;
        }
    }
    std::error_code error;
    std::filesystem::rename(fresh, file_, error);
    if (error) problem_ = tr("control_desks.json5 is not written");
}

void Desks::changed() {
    controls_.changed();
    save();
}

void Desks::open_port() {
    api_problem_.clear();
    if (!port_.start(static_cast<std::uint16_t>(api_port_), api_problem_)) {
        std::cerr << trf("the cab for other programs: %s", api_problem_.c_str()) << std::endl;
        return;
    }
    std::cout << trf("the cab for other programs: 127.0.0.1:%d", static_cast<int>(port_.port())) << std::endl;
}

void Desks::set_api(const bool on) {
    remember("cab_api", on ? "1" : "0");
    remember("cab_api_port", std::to_string(api_port_));
    api_problem_.clear();
    if (on) open_port();
    else port_.stop(); // its clients are let go in answer()
}

void Desks::leave(CabHands& hands) {
    controls_.leave(hands);
    api_.leave(hands);
}

std::optional<float> Desks::drawn(const CabHands& hands, const std::size_t control) const {
    const auto by_axis = controls_.drawn(hands, control);
    return by_axis ? by_axis : api_.drawn(hands, control);
}

void Desks::answer(CabHands* hands, const CabPanel& panel, const double dt) {
    if (!port_.running()) {
        if (api_.clients() == 0) return;
        api_.left_all(hands); // switched off
        return;
    }
    for (const auto& e : said_) {
        switch (e.kind) {
        case LinePort::Event::Kind::joined: api_.joined(e.client); break;
        case LinePort::Event::Kind::line: api_.said(e.client, e.line); break;
        case LinePort::Event::Kind::left: api_.left(e.client, hands); break;
        }
    }
    said_.clear();
    api_.update(hands, panel, dt);
    for (const auto& [client, line] : api_.take_lines()) port_.send(client, line);
}

void Desks::read(const double dt, const bool in_cab) {
    if (port_.running()) port_.poll(said_);
    else said_.clear();
    read_devices(dt, in_cab);
}

void Desks::read_devices(const double dt, const bool in_cab) {
    if (!reading()) {
        if (source_) { // the last assignment taken off, the window shut
            source_.reset();
            script_ = nullptr;
            controls_.devices({});
        }
        return;
    }
    if (!source_) {
        if (const char* test = std::getenv("OPENRTS_TEST_DESK")) {
            std::string error;
            auto script = ScriptedDesks::load(std::filesystem::path(test), error);
            if (!script) {
                std::cerr << "test: no control desk: " << error << std::endl;
                script = std::make_unique<ScriptedDesks>();
            }
            script_ = script.get();
            source_ = std::move(script);
        } else {
            source_ = system_desks(known_);
        }
    }
    if (script_) {
        if (in_cab) script_time_ += dt;
        script_->set_time(script_time_);
    }
    if (source_->read(devices_)) controls_.devices(devices_);
}

} // namespace openrts::viewer
