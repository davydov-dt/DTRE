// openRTS: https://github.com/SmileDoge/openRTS
// Copyright (C) 2026-2027 SmileDoge and openRTS contributors
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// A small C++ layer over train_plugin.h for plugin authors: derive from
// dtre::Locomotive, then DTRE_TRAIN_PLUGIN(MyLoco, "name") exports the
// entry point. Header-only, no openRTS libraries needed.
//
//   class MyLoco : public dtre::Locomotive {
//   public:
//       MyLoco(dtre::Host host, const DtreTrainSetup& setup) : dtre::Locomotive(host) {
//           throttle_ = this->host().control("C_KM");
//       }
//       void step(double dt, const DtreTrainInputs& in, DtreTrainOutputs& out) override { ... }
//   private:
//       DtreHandle throttle_;
//   };
//   DTRE_TRAIN_PLUGIN(MyLoco, "my loco")
//
// On a WebAssembly target (__wasm__) the same source exports the dtre_wasm_*
// entry points of dtre_wasm.h instead of dtre_train_plugin.

#include <cstdint>
#include <memory>
#include <new>
#include <string>

#include <openrts/plugin/train_plugin.h>
#ifdef __wasm__
#include <cstdlib>
#include <cstring>

#include <openrts/plugin/dtre_wasm.h>
#endif

namespace dtre {

class Host {
public:
#ifdef __wasm__
    explicit Host(const DtreHost* = nullptr) {}
    [[nodiscard]] DtreHandle control(const char* name) const {
        return name ? dtre_i_find_control(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(name)),
                                          static_cast<std::uint32_t>(std::strlen(name)))
                    : -1;
    }
    [[nodiscard]] float state(DtreHandle control) const { return dtre_i_control(control); }
    void set(DtreHandle control, float state) const { dtre_i_set_control(control, state); }
    [[nodiscard]] DtreHandle indicator(const char* name) const {
        return name ? dtre_i_find_indicator(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(name)),
                                            static_cast<std::uint32_t>(std::strlen(name)))
                    : -1;
    }
    void show(DtreHandle indicator, float value, std::uint32_t state = 0) const { dtre_i_set_indicator(indicator, value, state); }
    void sound(std::uint32_t trigger, bool cab = true) const { dtre_i_sound_trigger(cab ? 1u : 0u, trigger); }
    [[nodiscard]] float parameter(const char* name, float fallback) const {
        return name ? dtre_i_parameter(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(name)),
                                       static_cast<std::uint32_t>(std::strlen(name)), fallback)
                    : fallback;
    }
    void message(std::uint32_t kind, const std::string& utf8) const {
        dtre_i_message(kind, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(utf8.data())),
                       static_cast<std::uint32_t>(utf8.size()));
    }
    void log(std::uint32_t level, const std::string& utf8) const {
        dtre_i_log(level, static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(utf8.data())),
                   static_cast<std::uint32_t>(utf8.size()));
    }
#else
    explicit Host(const DtreHost* host = nullptr) : host_(host) {}
    [[nodiscard]] DtreHandle control(const char* name) const { return has(&DtreHost::find_control) ? host_->find_control(host_->ctx, name) : -1; }
    [[nodiscard]] float state(DtreHandle control) const { return has(&DtreHost::control) ? host_->control(host_->ctx, control) : 0.0f; }
    void set(DtreHandle control, float state) const { if (has(&DtreHost::set_control)) host_->set_control(host_->ctx, control, state); }
    [[nodiscard]] DtreHandle indicator(const char* name) const { return has(&DtreHost::find_indicator) ? host_->find_indicator(host_->ctx, name) : -1; }
    void show(DtreHandle indicator, float value, std::uint32_t state = 0) const {
        if (has(&DtreHost::set_indicator)) host_->set_indicator(host_->ctx, indicator, value, state);
    }
    void sound(std::uint32_t trigger, bool cab = true) const { if (has(&DtreHost::sound_trigger)) host_->sound_trigger(host_->ctx, cab ? 1u : 0u, trigger); }
    [[nodiscard]] float parameter(const char* name, float fallback) const {
        return has(&DtreHost::parameter) ? host_->parameter(host_->ctx, name, fallback) : fallback;
    }
    void message(std::uint32_t kind, const std::string& utf8) const { if (has(&DtreHost::message)) host_->message(host_->ctx, kind, utf8.c_str()); }
    void log(std::uint32_t level, const std::string& utf8) const { if (has(&DtreHost::log)) host_->log(host_->ctx, level, utf8.c_str()); }
#endif

private:
    // A member is usable when the host's struct is large enough to have it.
    template <class M>
    [[nodiscard]] bool has(M DtreHost::*member) const {
        if (!host_) return false;
        static const DtreHost probe{};
        const auto offset = static_cast<std::size_t>(reinterpret_cast<const char*>(&(probe.*member)) -
                                                     reinterpret_cast<const char*>(&probe));
        return offset + sizeof(M) <= host_->size && host_->*member != nullptr;
    }
    const DtreHost* host_;
};

class Locomotive {
public:
    explicit Locomotive(Host host) : host_(host) {}
    virtual ~Locomotive() = default;
    virtual void step(double dt, const DtreTrainInputs& inputs, DtreTrainOutputs& outputs) = 0;
    // CanSwitch: false refuses the move.
    virtual bool request(DtreHandle control, float from, float to) {
        (void)control;
        (void)from;
        (void)to;
        return true;
    }
    // Switched.
    virtual void changed(DtreHandle control, float previous) {
        (void)control;
        (void)previous;
    }
    [[nodiscard]] const Host& host() const noexcept { return host_; }

private:
    Host host_;
};

template <class T>
void* make_locomotive(const Host& host, const DtreTrainSetup& setup) {
#if defined(__cpp_exceptions)
    try {
        return new T(host, setup);
    } catch (...) {
        return nullptr;
    }
#else
    return new (std::nothrow) T(host, setup);
#endif
}

template <class T>
const DtreTrainPlugin* plugin_table(const char* name) {
    static const DtreTrainPlugin table{
        sizeof(DtreTrainPlugin),
        DTRE_TRAIN_API_VERSION,
        name,
        [](const DtreHost* host, const DtreTrainSetup* setup) -> void* {
            return make_locomotive<T>(Host(host), *setup);
        },
        [](void* plugin) { delete static_cast<T*>(plugin); },
        [](void* plugin, double dt, const DtreTrainInputs* inputs, DtreTrainOutputs* outputs) {
            static_cast<T*>(plugin)->step(dt, *inputs, *outputs);
        },
        [](void* plugin, DtreHandle control, float from, float to) -> std::int32_t {
            return static_cast<T*>(plugin)->request(control, from, to) ? 1 : 0;
        },
        [](void* plugin, DtreHandle control, float previous) { static_cast<T*>(plugin)->changed(control, previous); },
    };
    return &table;
}

} // namespace dtre

// Sources written against the ORTS spellings keep compiling.
namespace orts = dtre;

#if defined(__wasm__)
#define DTRE_TRAIN_PLUGIN(Class, Name)                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_wasm_abi_version") std::int32_t dtre_wasm_abi_version_export() {              \
        return static_cast<std::int32_t>(DTRE_WASM_ABI_VERSION);                                                   \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_alloc") std::uint64_t dtre_wasm_alloc_export(std::uint64_t bytes) {           \
        return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(std::malloc(static_cast<std::size_t>(bytes)))); \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_free") void dtre_wasm_free_export(std::uint64_t ptr, std::uint64_t) {         \
        std::free(reinterpret_cast<void*>(static_cast<std::uintptr_t>(ptr)));                                      \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_name") std::uint64_t dtre_wasm_name_export() {                                \
        static const char name[] = Name;                                                                           \
        return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(name));                                 \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_create") std::uint64_t dtre_wasm_create_export(                               \
        std::uint64_t setup_ptr, std::uint64_t name_ptr, std::uint32_t name_len) {                                  \
        if (!setup_ptr) return 0;                                                                                  \
        const auto* ws = reinterpret_cast<const DtreWasmSetup*>(static_cast<std::uintptr_t>(setup_ptr));           \
        if (ws->size < sizeof(DtreWasmSetup)) return 0;                                                            \
        DtreTrainSetup setup{};                                                                                    \
        setup.size = sizeof(setup);                                                                                \
        setup.engine_name = name_ptr ? reinterpret_cast<const char*>(static_cast<std::uintptr_t>(name_ptr)) : "";   \
        (void)name_len;                                                                                            \
        setup.engine_kind = ws->engine_kind;                                                                       \
        setup.num_engines = ws->num_engines;                                                                       \
        setup.num_axles = ws->num_axles;                                                                           \
        setup.mass = ws->mass;                                                                                     \
        void* p = ::dtre::make_locomotive<Class>(::dtre::Host{}, setup);                                           \
        return static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(p));                                    \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_destroy") void dtre_wasm_destroy_export(std::uint64_t ctx) {                  \
        delete static_cast<Class*>(reinterpret_cast<void*>(static_cast<std::uintptr_t>(ctx)));                     \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_step") void dtre_wasm_step_export(                                            \
        std::uint64_t ctx, double dt, std::uint64_t in_ptr, std::uint64_t out_ptr) {                               \
        if (!ctx || !in_ptr || !out_ptr) return;                                                                   \
        static_cast<Class*>(reinterpret_cast<void*>(static_cast<std::uintptr_t>(ctx)))                             \
            ->step(dt, *reinterpret_cast<const DtreTrainInputs*>(static_cast<std::uintptr_t>(in_ptr)),             \
                   *reinterpret_cast<DtreTrainOutputs*>(static_cast<std::uintptr_t>(out_ptr)));                    \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_control_request") std::int32_t dtre_wasm_request_export(                      \
        std::uint64_t ctx, std::int32_t control, float from, float to) {                                           \
        if (!ctx) return 0;                                                                                        \
        return static_cast<Class*>(reinterpret_cast<void*>(static_cast<std::uintptr_t>(ctx)))                      \
                       ->request(control, from, to) ? 1 : 0;                                                       \
    }                                                                                                              \
    extern "C" DTRE_WASM_EXPORT("dtre_control_changed") void dtre_wasm_changed_export(                              \
        std::uint64_t ctx, std::int32_t control, float previous) {                                                 \
        if (!ctx) return;                                                                                          \
        static_cast<Class*>(reinterpret_cast<void*>(static_cast<std::uintptr_t>(ctx)))                             \
            ->changed(control, previous);                                                                          \
    }
#else
#define DTRE_TRAIN_PLUGIN(Class, Name)                                                                   \
    extern "C" DTRE_PLUGIN_EXPORT const DtreTrainPlugin* dtre_train_plugin(std::uint32_t host_api_version) { \
        return host_api_version >= 1 ? ::dtre::plugin_table<Class>(Name) : nullptr;                      \
    }
#endif

#ifndef ORTS_TRAIN_PLUGIN
#define ORTS_TRAIN_PLUGIN(Class, Name) DTRE_TRAIN_PLUGIN(Class, Name)
#endif
