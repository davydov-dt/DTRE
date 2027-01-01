// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#include "picture_maker.hpp"

#include <chrono>
#include <exception>
#include <tuple>
#include <utility>

namespace openrts::editor {

PictureMaker::~PictureMaker() {
    for (auto& job : jobs_)
        if (job.made.valid()) job.made.wait();
}

ImTextureID PictureMaker::get(const Bridge& bridge, const std::string& key, const Make& make, const bool first) {
    if (!bridge.picture) return ImTextureID{};
    if (const auto texture = bridge.picture(key, 0, 0, {})) return texture;
    if (failed_.contains(key)) return ImTextureID{};
    for (const auto& job : jobs_)
        if (job.key == key) return ImTextureID{};
    auto& asked = asked_[key];
    if (!asked.make) {
        asked.make = make;
        asked.serial = ++serial_;
    }
    asked.frame = frame_;
    asked.first = first;
    return ImTextureID{};
}

void PictureMaker::poll(const Bridge& bridge) {
    ++frame_;
    for (auto it = jobs_.begin(); it != jobs_.end();) {
        if (it->made.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        Picture picture;
        try {
            picture = it->made.get();
        } catch (const std::exception&) {
            picture = {}; // no memory for it: no picture
        }
        if (picture.pixels.empty() || !bridge.picture || !bridge.picture(it->key, picture.width, picture.height, picture.pixels)) {
            if (failed_.size() > 4096) failed_.clear();
            failed_.insert(it->key);
        }
        it = jobs_.erase(it);
    }
    while (jobs_.size() < at_once) {
        auto next = asked_.end();
        for (auto it = asked_.begin(); it != asked_.end();) {
            if (it->second.frame + 2 < frame_) { // not shown any more
                it = asked_.erase(it);
                continue;
            }
            if (next == asked_.end()
                || std::tuple(!it->second.first, it->second.serial) < std::tuple(!next->second.first, next->second.serial))
                next = it;
            ++it;
        }
        if (next == asked_.end()) break;
        jobs_.push_back({next->first, std::async(std::launch::async, std::move(next->second.make))});
        asked_.erase(next);
    }
}

} // namespace openrts::editor
