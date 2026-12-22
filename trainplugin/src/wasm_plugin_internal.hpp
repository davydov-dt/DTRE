#pragma once

// What native_plugin.cpp calls of wasm_plugin.cpp (a WebAssembly train
// plugin behind the native plugins' table, docs/wasm-plugins.md).

#include <filesystem>
#include <string>

#include <openrts/plugin/train_plugin.h>

namespace openrts::trainplugin {
namespace detail {

// The table NativeLocomotive calls a WebAssembly plugin through (its context
// is the WasmPlugin wasm_create made).
[[nodiscard]] const DtreTrainPlugin& wasm_table();
// Reads and instantiates `file`, then creates its plugin context from `host`
// and `setup`; nullptr and `error` on failure, `name` the plugin's own name
// when it exports one.
[[nodiscard]] void* wasm_create(const std::filesystem::path& file, const DtreHost* host, const DtreTrainSetup* setup,
                                std::string& name, std::string& error);
[[nodiscard]] bool wasm_failed(const void* context) noexcept;
[[nodiscard]] std::string wasm_failure(const void* context);

} // namespace detail
} // namespace openrts::trainplugin
