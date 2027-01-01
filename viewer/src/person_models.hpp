// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The figures of people (renderer/person_shape.hpp) as the scene draws them:
// asked for by name, read one after another off the frame, handed to the
// model library. Shared by the players' figures and the platforms' people.

#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <glm/vec3.hpp>

#include <openrts/core/vfs.hpp>
#include <openrts/renderer/model_library.hpp>
#include <openrts/renderer/person_shape.hpp>

namespace openrts::viewer {

class PersonModels {
public:
    // A figure in a set of colours. It stays where it is while the
    // PersonModels do.
    struct Person {
        core::VirtualPath path;  // the model's (renderer::person_path)
        std::string figure;
        bool given = false;      // to the library; then the rest is known
        core::VirtualPath graph; // what plays its clips
        glm::vec3 eye{0.0f};     // where its eyes are, as it was made
    };

    explicit PersonModels(std::shared_ptr<const core::Vfs> vfs) : vfs_(std::move(vfs)) {}
    ~PersonModels();
    PersonModels(const PersonModels&) = delete;
    PersonModels& operator=(const PersonModels&) = delete;

    // Asked for: read when its turn comes.
    [[nodiscard]] const Person& ask(std::string_view figure, std::uint32_t colours = 0);
    // Its model when it is in; null meanwhile, and for good without the pack.
    [[nodiscard]] static renderer::RenderModel* model(renderer::ModelLibrary& library, const Person& person) {
        return person.given ? library.find(person.path) : nullptr;
    }
    // Each frame: what was read goes to the library, the next ones are read.
    void update(renderer::ModelLibrary& library);

private:
    struct Read {
        renderer::StreamedModelAsset asset;
        std::string graph;
        glm::vec3 eye{0.0f};
    };

    std::shared_ptr<const core::Vfs> vfs_;
    std::unordered_map<std::string, std::unique_ptr<Person>> asked_; // by "<figure>.<colours>"
    std::deque<Person*> queue_;
    std::vector<Person*> read_; // by reading_, in this order
    std::future<std::vector<Read>> reading_;
    bool told_ = false;
};

} // namespace openrts::viewer
