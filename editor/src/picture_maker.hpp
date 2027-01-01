// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Pictures the editor makes itself (a material's ball, an image of the
// project), on workers, those asked for last kept, then put on the card
// under their key (Bridge::picture): another content, another key.

#include <openrts/editor/host.hpp>

#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace openrts::editor {

class PictureMaker {
public:
    struct Picture {
        std::uint32_t width = 0, height = 0;
        std::vector<std::uint8_t> pixels; // RGBA8, straight alpha, rows from the top
    };
    using Make = std::function<Picture()>;

    PictureMaker() = default;
    ~PictureMaker();
    PictureMaker(const PictureMaker&) = delete;
    PictureMaker& operator=(const PictureMaker&) = delete;

    // Once a frame: those made put on the card, the next begun.
    void poll(const Bridge& bridge);
    // The picture `key`, asked for in each frame it is shown (`make` is run
    // on a worker); 0: not made yet, or it cannot be (failed()). `first`:
    // before the others.
    [[nodiscard]] ImTextureID get(const Bridge& bridge, const std::string& key, const Make& make, bool first = false);
    [[nodiscard]] bool failed(const std::string& key) const { return failed_.contains(key); }

private:
    static constexpr std::size_t at_once = 3;
    struct Asked {
        Make make;
        std::uint64_t frame = 0, serial = 0;
        bool first = false;
    };
    struct Job {
        std::string key;
        std::future<Picture> made;
    };
    std::map<std::string, Asked> asked_;
    std::vector<Job> jobs_;
    std::set<std::string> failed_;
    std::uint64_t frame_ = 0, serial_ = 0;
};

} // namespace openrts::editor
