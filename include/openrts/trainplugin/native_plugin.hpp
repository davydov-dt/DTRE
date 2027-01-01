// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Native openRTS locomotive plugins (include/openrts/plugin/train_plugin.h):
// a 64-bit DLL in the game process. NativeLocomotive is the simulation's
// controller for one locomotive running such a plugin; CabModel is the cab
// state it works on (the same .sd model the legacy bridge mirrors).

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <openrts/core/vfs.hpp>
#include <openrts/formats/cab_description.hpp>
#include <openrts/formats/rolling_stock.hpp>
#include <openrts/plugin/train_plugin.h>
#include <openrts/simulation/train.hpp>

namespace openrts::trainplugin {

struct ScriptPlugin; // script_plugin.cpp

// Cab switches and indicators by their .sd names, with RTS's movement: a
// switch asked to a new state gets there after its AnimTime, then counts as
// changed (Switched).
class CabModel {
public:
    explicit CabModel(const formats::CabDescription* description);

    struct Control {
        std::string name;
        std::uint32_t states = 2;
        float anim_time{};
        float state{};      // where it is
        float target{};     // where it goes
        float frame{};      // animation position
        bool key = false;
    };
    struct Indicator {
        std::string name;
        float value{};
        std::uint32_t state{};
    };

    [[nodiscard]] DtreHandle find_control(std::string_view name) const;
    [[nodiscard]] DtreHandle find_indicator(std::string_view name) const;
    [[nodiscard]] std::vector<Control>& controls() noexcept { return controls_; }
    [[nodiscard]] const std::vector<Control>& controls() const noexcept { return controls_; }
    [[nodiscard]] std::vector<Indicator>& indicators() noexcept { return indicators_; }
    [[nodiscard]] const std::vector<Indicator>& indicators() const noexcept { return indicators_; }
    // Moves the controls; returns those that arrived (handle, previous state).
    std::vector<std::pair<DtreHandle, float>> step(float dt);

private:
    std::vector<Control> controls_;
    std::vector<Indicator> indicators_;
};

class NativeLocomotive final : public simulation::CarModule {
public:
    // Loads `dll` and creates the plugin for `engine`; nullptr with `error`.
    [[nodiscard]] static std::unique_ptr<NativeLocomotive> load(const std::filesystem::path& dll,
                                                                const formats::WagonDefinition& engine,
                                                                const formats::CabDescription* cab, std::string* error);
    // A Luau plugin (DTRETrainPlugin ( "logic.luau" ), docs/mods-api.md §7):
    // the file and its require()s read through `vfs`, run in a sandboxed VM
    // of its own under script_plugin.hpp's limits; nullptr with `error`
    // when it does not compile, run or start (OnInit).
    [[nodiscard]] static std::unique_ptr<NativeLocomotive> load_script(std::shared_ptr<const core::Vfs> vfs,
                                                                       const core::VirtualPath& file,
                                                                       const formats::WagonDefinition& engine,
                                                                       const formats::CabDescription* cab, std::string* error);
    // A WebAssembly plugin (DTRETrainPlugin ( "logic.wasm" ), dtre_wasm.h):
    // wasm32 or memory64, sandboxed in Wasmtime; nullptr with `error`.
    [[nodiscard]] static std::unique_ptr<NativeLocomotive> load_wasm(const std::filesystem::path& wasm,
                                                                    const formats::WagonDefinition& engine,
                                                                    const formats::CabDescription* cab, std::string* error);
    // DTRETrainPlugin names a Luau plugin (by its extension), not a DLL.
    [[nodiscard]] static bool is_script(std::string_view file) noexcept;
    [[nodiscard]] static bool is_wasm(std::string_view file) noexcept;
    ~NativeLocomotive() override;

    [[nodiscard]] std::string_view name() const override { return "plugin"; }
    void step(double dt, const simulation::EngineInputs& inputs, simulation::EngineDemands& demands) override;
    // The driver moves control `handle` to `state`: the plugin may refuse.
    bool operate(DtreHandle handle, float state);
    void set_player(bool player) noexcept { player_ = player; }

    [[nodiscard]] CabModel& cab() noexcept { return cab_; }
    [[nodiscard]] const DtreTrainOutputs& outputs() const noexcept { return outputs_; }
    [[nodiscard]] std::vector<std::uint32_t> take_sounds(bool cab);
    [[nodiscard]] std::vector<std::string> take_messages();
    [[nodiscard]] const std::string& plugin_name() const noexcept { return name_; }
    [[nodiscard]] const formats::WagonDefinition* definition() const noexcept { return engine_; }
    // A Luau plugin that failed (an error, its memory, a call past its time):
    // from then the module given here (the car's default one) drives the
    // car, and the caller lets the plugin go (failed()).
    void set_fallback(std::unique_ptr<simulation::CarModule> module);
    [[nodiscard]] bool failed() const noexcept;
    [[nodiscard]] std::string failure() const;
    // A saved game: a Luau plugin's OnSave() data (OnLoad(data) when read).
    void save(simulation::StateWriter& out, std::string_view prefix) const override;
    void restore(const simulation::StateReader& in, std::string_view prefix) override;

private:
    explicit NativeLocomotive(const formats::CabDescription* cab) : cab_(cab) {}

    void* module_ = nullptr;
    const DtreTrainPlugin* plugin_ = nullptr;
    void* context_ = nullptr;
    DtreHost host_{};
    CabModel cab_;
    const formats::WagonDefinition* engine_ = nullptr;
    DtreTrainOutputs outputs_{};
    double time_{};
    bool player_ = true;
    std::vector<std::uint32_t> sounds_ext_, sounds_cab_;
    std::vector<std::string> messages_;
    std::string name_;
    bool script_ = false; // a Luau plugin (script_plugin.cpp's), context_ its state
    bool wasm_ = false;   // a WebAssembly plugin (wasm_plugin.cpp's), context_ its state
    std::unique_ptr<simulation::CarModule> fallback_;

    friend struct NativeHostCalls;
    friend struct ScriptPlugin;
};

} // namespace openrts::trainplugin
