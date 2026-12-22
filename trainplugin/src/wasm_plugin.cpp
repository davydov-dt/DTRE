#include "wasm_plugin_internal.hpp"

#include <wasmtime.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <openrts/plugin/dtre_wasm.h>

namespace openrts::trainplugin::detail {
namespace {

constexpr std::size_t kMemoryLimit = 256u << 20; // 256 MiB per plugin
constexpr std::uint32_t kMaxText = 64u << 10;    // a string from the guest
constexpr std::uint64_t align8(const std::uint64_t n) { return (n + 7u) & ~std::uint64_t{7u}; }

std::string take_error(wasmtime_error_t* err) {
    wasm_name_t message{};
    wasmtime_error_message(err, &message);
    std::string text(message.data ? message.data : "", message.size);
    wasm_byte_vec_delete(&message);
    wasmtime_error_delete(err);
    return text;
}

std::string take_trap(wasm_trap_t* trap) {
    wasm_message_t message{};
    wasm_trap_message(trap, &message);
    std::string text(message.data ? message.data : "", message.size);
    wasm_byte_vec_delete(&message);
    wasm_trap_delete(trap);
    return text;
}

wasm_trap_t* trap(const char* text) { return wasmtime_trap_new(text, std::strlen(text)); }

struct WasmPlugin {
    wasmtime_store_t* store = nullptr;
    wasmtime_context_t* context = nullptr;
    wasmtime_instance_t instance{};
    wasmtime_memory_t memory{};
    bool memory_ready = false;
    DtreHost host{};
    std::shared_ptr<wasmtime_module_t> module;
    wasmtime_func_t f_destroy{};
    wasmtime_func_t f_step{};
    wasmtime_func_t f_request{};
    wasmtime_func_t f_changed{};
    wasmtime_func_t f_alloc{};
    bool has_request = false;
    bool has_changed = false;
    std::uint64_t guest_ctx = 0;
    std::uint64_t io_setup = 0;
    std::uint64_t io_name = 0;
    std::uint64_t io_inputs = 0;
    std::uint64_t io_outputs = 0;
    bool failed = false;
    std::string failure;
    std::string name;
};

// One Wasmtime engine for the process, and compiled modules cached by content.
// Compiling once and instantiating per locomotive keeps the step hot path free
// of compilation; Cranelift's optimizing tier is Wasmtime's default.
struct WasmRuntime {
    wasm_engine_t* engine = nullptr;
    std::mutex mutex;
    std::unordered_map<std::uint64_t, std::shared_ptr<wasmtime_module_t>> modules;

    WasmRuntime() {
        wasm_config_t* config = wasm_config_new();
        wasmtime_config_wasm_memory64_set(config, true);
        wasmtime_config_consume_fuel_set(config, false);
        wasmtime_config_cranelift_opt_level_set(config, WASMTIME_OPT_LEVEL_SPEED);
        wasmtime_config_debug_info_set(config, false);
#ifdef WASMTIME_FEATURE_THREADS
        wasmtime_config_wasm_threads_set(config, false);
#endif
        engine = wasm_engine_new_with_config(config);
    }
    ~WasmRuntime() {
        modules.clear();
        if (engine) wasm_engine_delete(engine);
    }
};

WasmRuntime& runtime() {
    static WasmRuntime instance;
    return instance;
}

std::uint64_t fnv1a(const std::vector<std::uint8_t>& bytes) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const auto b : bytes) {
        hash ^= b;
        hash *= 1099511628211ull;
    }
    hash ^= bytes.size();
    hash *= 1099511628211ull;
    return hash;
}

std::shared_ptr<wasmtime_module_t> load_module(const std::vector<std::uint8_t>& bytes, std::string& error) {
    auto& rt = runtime();
    if (!rt.engine) {
        error = "wasmtime engine is unavailable";
        return nullptr;
    }
    const auto hash = fnv1a(bytes);
    {
        std::lock_guard lock(rt.mutex);
        if (const auto it = rt.modules.find(hash); it != rt.modules.end()) return it->second;
    }
    wasmtime_module_t* raw = nullptr;
    if (wasmtime_error_t* err = wasmtime_module_new(rt.engine, bytes.data(), bytes.size(), &raw)) {
        error = take_error(err);
        return nullptr;
    }
    if (!raw) {
        error = "wasmtime: module compilation failed";
        return nullptr;
    }
    std::shared_ptr<wasmtime_module_t> module(raw, &wasmtime_module_delete);
    std::lock_guard lock(rt.mutex);
    const auto [it, inserted] = rt.modules.emplace(hash, module);
    return inserted ? module : it->second;
}

bool read_file(const std::filesystem::path& file, std::vector<std::uint8_t>& bytes, std::string& error) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        error = "cannot open " + file.string();
        return false;
    }
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (bytes.size() < 8 || bytes[0] != 0x00 || bytes[1] != 'a' || bytes[2] != 's' || bytes[3] != 'm') {
        error = "not a WebAssembly module: " + file.string();
        return false;
    }
    return true;
}

bool memory_range(WasmPlugin* self, wasmtime_context_t* context, std::uint64_t offset, std::uint64_t length,
                  std::uint8_t** out, const char* what, std::string* why) {
    if (!self->memory_ready) {
        if (why) *why = std::string(what) + ": plugin memory is not ready";
        return false;
    }
    std::uint8_t* base = wasmtime_memory_data(context, &self->memory);
    const std::size_t size = wasmtime_memory_data_size(context, &self->memory);
    if (!base || offset > size || length > static_cast<std::uint64_t>(size) - offset) {
        if (why) *why = std::string(what) + ": guest memory access out of bounds";
        return false;
    }
    *out = base + static_cast<std::size_t>(offset);
    return true;
}

bool write_mem(WasmPlugin* self, std::uint64_t offset, const void* source, std::size_t length, std::string* why = nullptr) {
    std::uint8_t* target = nullptr;
    if (!memory_range(self, self->context, offset, length, &target, "write", why)) return false;
    if (length) std::memcpy(target, source, length);
    return true;
}

bool read_mem(WasmPlugin* self, std::uint64_t offset, void* target, std::size_t length, std::string* why = nullptr) {
    std::uint8_t* source = nullptr;
    if (!memory_range(self, self->context, offset, length, &source, "read", why)) return false;
    if (length) std::memcpy(target, source, length);
    return true;
}

bool read_text(WasmPlugin* self, wasmtime_context_t* context, std::uint64_t offset, std::uint32_t length,
               std::string& text, const char* what) {
    if (length > kMaxText) return false;
    std::uint8_t* source = nullptr;
    if (!memory_range(self, context, offset, length, &source, what, nullptr)) return false;
    text.assign(reinterpret_cast<const char*>(source), length);
    return true;
}

bool call(WasmPlugin* self, const wasmtime_func_t* function, const wasmtime_val_t* args, std::size_t nargs,
          wasmtime_val_t* results, std::size_t nresults, std::string& why) {
    wasm_trap_t* trap_value = nullptr;
    if (wasmtime_error_t* err = wasmtime_func_call(self->context, function, args, nargs, results, nresults, &trap_value)) {
        why = take_error(err);
        return false;
    }
    if (trap_value) {
        why = take_trap(trap_value);
        return false;
    }
    return true;
}

// --- the host imports the guest calls ----------------------------------------

wasm_trap_t* host_find_control(void* env, wasmtime_caller_t* caller, const wasmtime_val_t* args, std::size_t nargs,
                               wasmtime_val_t* results, std::size_t nresults) {
    (void)nargs;
    (void)nresults;
    auto* self = static_cast<WasmPlugin*>(env);
    std::string name;
    if (!read_text(self, wasmtime_caller_context(caller), static_cast<std::uint64_t>(args[0].of.i64),
                   static_cast<std::uint32_t>(args[1].of.i32), name, "find_control"))
        return trap("dtre.find_control: bad string in guest memory");
    results[0].kind = WASMTIME_I32;
    results[0].of.i32 = self->host.find_control ? self->host.find_control(self->host.ctx, name.c_str()) : -1;
    return nullptr;
}

wasm_trap_t* host_control(void* env, wasmtime_caller_t*, const wasmtime_val_t* args, std::size_t, wasmtime_val_t* results,
                          std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    results[0].kind = WASMTIME_F32;
    results[0].of.f32 = self->host.control ? self->host.control(self->host.ctx, args[0].of.i32) : 0.0f;
    return nullptr;
}

wasm_trap_t* host_set_control(void* env, wasmtime_caller_t*, const wasmtime_val_t* args, std::size_t, wasmtime_val_t*,
                              std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    if (self->host.set_control) self->host.set_control(self->host.ctx, args[0].of.i32, args[1].of.f32);
    return nullptr;
}

wasm_trap_t* host_find_indicator(void* env, wasmtime_caller_t* caller, const wasmtime_val_t* args, std::size_t,
                                 wasmtime_val_t* results, std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    std::string name;
    if (!read_text(self, wasmtime_caller_context(caller), static_cast<std::uint64_t>(args[0].of.i64),
                   static_cast<std::uint32_t>(args[1].of.i32), name, "find_indicator"))
        return trap("dtre.find_indicator: bad string in guest memory");
    results[0].kind = WASMTIME_I32;
    results[0].of.i32 = self->host.find_indicator ? self->host.find_indicator(self->host.ctx, name.c_str()) : -1;
    return nullptr;
}

wasm_trap_t* host_set_indicator(void* env, wasmtime_caller_t*, const wasmtime_val_t* args, std::size_t, wasmtime_val_t*,
                                std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    if (self->host.set_indicator)
        self->host.set_indicator(self->host.ctx, args[0].of.i32, args[1].of.f32, static_cast<std::uint32_t>(args[2].of.i32));
    return nullptr;
}

wasm_trap_t* host_sound_trigger(void* env, wasmtime_caller_t*, const wasmtime_val_t* args, std::size_t, wasmtime_val_t*,
                                std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    if (self->host.sound_trigger)
        self->host.sound_trigger(self->host.ctx, static_cast<std::uint32_t>(args[0].of.i32),
                                 static_cast<std::uint32_t>(args[1].of.i32));
    return nullptr;
}

wasm_trap_t* host_parameter(void* env, wasmtime_caller_t* caller, const wasmtime_val_t* args, std::size_t,
                            wasmtime_val_t* results, std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    std::string name;
    if (!read_text(self, wasmtime_caller_context(caller), static_cast<std::uint64_t>(args[0].of.i64),
                   static_cast<std::uint32_t>(args[1].of.i32), name, "parameter"))
        return trap("dtre.parameter: bad string in guest memory");
    results[0].kind = WASMTIME_F32;
    results[0].of.f32 = self->host.parameter ? self->host.parameter(self->host.ctx, name.c_str(), args[2].of.f32)
                                             : args[2].of.f32;
    return nullptr;
}

wasm_trap_t* host_message(void* env, wasmtime_caller_t* caller, const wasmtime_val_t* args, std::size_t, wasmtime_val_t*,
                          std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    std::string text;
    if (!read_text(self, wasmtime_caller_context(caller), static_cast<std::uint64_t>(args[1].of.i64),
                   static_cast<std::uint32_t>(args[2].of.i32), text, "message"))
        return trap("dtre.message: bad string in guest memory");
    if (self->host.message) self->host.message(self->host.ctx, static_cast<std::uint32_t>(args[0].of.i32), text.c_str());
    return nullptr;
}

wasm_trap_t* host_log(void* env, wasmtime_caller_t* caller, const wasmtime_val_t* args, std::size_t, wasmtime_val_t*,
                      std::size_t) {
    auto* self = static_cast<WasmPlugin*>(env);
    std::string text;
    if (!read_text(self, wasmtime_caller_context(caller), static_cast<std::uint64_t>(args[1].of.i64),
                   static_cast<std::uint32_t>(args[2].of.i32), text, "log"))
        return trap("dtre.log: bad string in guest memory");
    if (self->host.log) self->host.log(self->host.ctx, static_cast<std::uint32_t>(args[0].of.i32), text.c_str());
    return nullptr;
}

wasm_functype_t* make_type(std::initializer_list<wasm_valkind_t> params, std::initializer_list<wasm_valkind_t> results) {
    wasm_valtype_vec_t pv{};
    wasm_valtype_vec_t rv{};
    if (params.size() == 0) {
        wasm_valtype_vec_new_empty(&pv);
    } else {
        std::vector<wasm_valtype_t*> values;
        values.reserve(params.size());
        for (const auto kind : params) values.push_back(wasm_valtype_new(kind));
        wasm_valtype_vec_new(&pv, values.size(), values.data());
    }
    if (results.size() == 0) {
        wasm_valtype_vec_new_empty(&rv);
    } else {
        std::vector<wasm_valtype_t*> values;
        values.reserve(results.size());
        for (const auto kind : results) values.push_back(wasm_valtype_new(kind));
        wasm_valtype_vec_new(&rv, values.size(), values.data());
    }
    return wasm_functype_new(&pv, &rv);
}

bool define_host(wasmtime_linker_t* linker, WasmPlugin* self, std::string& error) {
    struct Definition {
        const char* name;
        std::initializer_list<wasm_valkind_t> params;
        std::initializer_list<wasm_valkind_t> results;
        wasmtime_func_callback_t callback;
    };
    const Definition definitions[] = {
        {"find_control", {WASM_I64, WASM_I32}, {WASM_I32}, &host_find_control},
        {"control", {WASM_I32}, {WASM_F32}, &host_control},
        {"set_control", {WASM_I32, WASM_F32}, {}, &host_set_control},
        {"find_indicator", {WASM_I64, WASM_I32}, {WASM_I32}, &host_find_indicator},
        {"set_indicator", {WASM_I32, WASM_F32, WASM_I32}, {}, &host_set_indicator},
        {"sound_trigger", {WASM_I32, WASM_I32}, {}, &host_sound_trigger},
        {"parameter", {WASM_I64, WASM_I32, WASM_F32}, {WASM_F32}, &host_parameter},
        {"message", {WASM_I32, WASM_I64, WASM_I32}, {}, &host_message},
        {"log", {WASM_I32, WASM_I64, WASM_I32}, {}, &host_log},
    };
    for (const auto& d : definitions) {
        wasm_functype_t* type = make_type(d.params, d.results);
        if (!type) {
            error = "wasmtime: cannot build host function type";
            return false;
        }
        wasmtime_error_t* err =
            wasmtime_linker_define_func(linker, DTRE_WASM_IMPORT_MODULE, std::strlen(DTRE_WASM_IMPORT_MODULE), d.name,
                                        std::strlen(d.name), type, d.callback, self, nullptr);
        wasm_functype_delete(type);
        if (err) {
            error = take_error(err);
            return false;
        }
    }
    return true;
}

bool export_function(WasmPlugin* self, const char* name, wasmtime_func_t& out, bool required, std::string& error) {
    wasmtime_extern_t item{};
    if (!wasmtime_instance_export_get(self->context, &self->instance, name, std::strlen(name), &item)) {
        if (required) error = std::string("missing export ") + name;
        return !required;
    }
    if (item.kind != WASMTIME_EXTERN_FUNC) {
        wasmtime_extern_delete(&item);
        if (required) error = std::string("export ") + name + " is not a function";
        return !required;
    }
    out = item.of.func;
    wasmtime_extern_delete(&item);
    return true;
}

void free_wasm(WasmPlugin* self) {
    if (!self) return;
    if (self->store) wasmtime_store_delete(self->store);
    self->store = nullptr;
    self->module.reset();
    delete self;
}

} // namespace

void* wasm_create(const std::filesystem::path& file, const DtreHost* host, const DtreTrainSetup* setup, std::string& name,
                  std::string& error) {
    std::vector<std::uint8_t> bytes;
    if (!read_file(file, bytes, error)) return nullptr;
    auto module = load_module(bytes, error);
    if (!module) return nullptr;
    auto* self = new (std::nothrow) WasmPlugin;
    if (!self) {
        error = "out of memory";
        return nullptr;
    }
    self->module = std::move(module);
    if (host) self->host = *host;

    const auto fail = [&](std::string why) -> void* {
        error = std::move(why);
        free_wasm(self);
        return nullptr;
    };

    self->store = wasmtime_store_new(runtime().engine, nullptr, nullptr);
    if (!self->store) return fail("wasmtime: cannot create store");
    wasmtime_store_limiter(self->store, static_cast<std::int64_t>(kMemoryLimit), 10'000, 100, 16, 4);
    self->context = wasmtime_store_context(self->store);

    wasmtime_linker_t* linker = wasmtime_linker_new(runtime().engine);
    if (!linker) return fail("wasmtime: cannot create linker");
    std::string why;
    if (!define_host(linker, self, why)) {
        wasmtime_linker_delete(linker);
        return fail("host imports: " + why);
    }
    wasm_trap_t* trap_value = nullptr;
    wasmtime_error_t* instantiate_error =
        wasmtime_linker_instantiate(linker, self->context, self->module.get(), &self->instance, &trap_value);
    wasmtime_linker_delete(linker);
    if (instantiate_error) return fail("instantiate: " + take_error(instantiate_error));
    if (trap_value) return fail("instantiate: " + take_trap(trap_value));

    {
        wasmtime_extern_t item{};
        if (!wasmtime_instance_export_get(self->context, &self->instance, "memory", 6, &item))
            return fail("missing export memory");
        if (item.kind != WASMTIME_EXTERN_MEMORY) {
            wasmtime_extern_delete(&item);
            return fail("export memory is not a memory");
        }
        self->memory = item.of.memory;
        wasmtime_extern_delete(&item);
        self->memory_ready = true;
    }

    wasmtime_func_t f_abi{};
    wasmtime_func_t f_create{};
    if (!export_function(self, "dtre_wasm_abi_version", f_abi, true, why) ||
        !export_function(self, "dtre_alloc", self->f_alloc, true, why) ||
        !export_function(self, "dtre_create", f_create, true, why) ||
        !export_function(self, "dtre_destroy", self->f_destroy, true, why) ||
        !export_function(self, "dtre_step", self->f_step, true, why) ||
        !export_function(self, "dtre_control_request", self->f_request, false, why) ||
        !export_function(self, "dtre_control_changed", self->f_changed, false, why))
        return fail(why);
    self->has_request = self->f_request.store_id != 0;
    self->has_changed = self->f_changed.store_id != 0;

    {
        wasmtime_val_t result{};
        if (!call(self, &f_abi, nullptr, 0, &result, 1, why)) return fail("abi version: " + why);
        if (result.kind != WASMTIME_I32 || result.of.i32 != static_cast<std::int32_t>(DTRE_WASM_ABI_VERSION))
            return fail("unsupported WebAssembly plugin ABI version");
    }

    const std::uint32_t name_size = setup && setup->engine_name ? static_cast<std::uint32_t>(std::strlen(setup->engine_name)) : 0;
    const std::uint64_t name_bytes = static_cast<std::uint64_t>(name_size) + 1;
    const std::uint64_t setup_off = 0;
    const std::uint64_t name_off = align8(sizeof(DtreWasmSetup));
    const std::uint64_t inputs_off = align8(name_off + name_bytes);
    const std::uint64_t outputs_off = inputs_off + align8(sizeof(DtreTrainInputs));
    const std::uint64_t total = outputs_off + align8(sizeof(DtreTrainOutputs));
    wasmtime_val_t args[3]{};
    args[0].kind = WASMTIME_I64;
    args[0].of.i64 = static_cast<std::int64_t>(total);
    wasmtime_val_t result{};
    if (!call(self, &self->f_alloc, args, 1, &result, 1, why)) return fail("alloc: " + why);
    if (result.kind != WASMTIME_I64 || result.of.i64 <= 0) return fail("dtre_alloc returned no memory");
    const auto base = static_cast<std::uint64_t>(result.of.i64);
    self->io_setup = base + setup_off;
    self->io_name = base + name_off;
    self->io_inputs = base + inputs_off;
    self->io_outputs = base + outputs_off;

    DtreWasmSetup ws{};
    ws.size = sizeof(DtreWasmSetup);
    ws.engine_kind = setup ? setup->engine_kind : 1u;
    ws.num_engines = setup ? setup->num_engines : 0u;
    ws.num_axles = setup ? setup->num_axles : 0u;
    ws.mass = setup ? setup->mass : 0.0f;
    if (!write_mem(self, self->io_setup, &ws, sizeof(ws), &why)) return fail(why);
    if (name_size && !write_mem(self, self->io_name, setup->engine_name, name_size, &why)) return fail(why);
    const char zero = '\0';
    if (!write_mem(self, self->io_name + name_size, &zero, 1, &why)) return fail(why);

    wasmtime_val_t create_args[3]{};
    create_args[0].kind = WASMTIME_I64;
    create_args[0].of.i64 = static_cast<std::int64_t>(self->io_setup);
    create_args[1].kind = WASMTIME_I64;
    create_args[1].of.i64 = static_cast<std::int64_t>(self->io_name);
    create_args[2].kind = WASMTIME_I32;
    create_args[2].of.i32 = static_cast<std::int32_t>(name_size);
    if (!call(self, &f_create, create_args, 3, &result, 1, why)) return fail("create: " + why);
    if (result.kind != WASMTIME_I64 || result.of.i64 == 0) return fail("plugin create returned null");
    self->guest_ctx = static_cast<std::uint64_t>(result.of.i64);

    wasmtime_func_t f_name{};
    if (export_function(self, "dtre_name", f_name, false, why) && f_name.store_id != 0) {
        wasmtime_val_t name_result{};
        if (call(self, &f_name, nullptr, 0, &name_result, 1, why) && name_result.kind == WASMTIME_I64 &&
            name_result.of.i64 > 0) {
            std::uint8_t* text = nullptr;
            const auto available = wasmtime_memory_data_size(self->context, &self->memory);
            const auto offset = static_cast<std::uint64_t>(name_result.of.i64);
            if (offset < available && memory_range(self, self->context, offset, 1, &text, "name", nullptr)) {
                const auto limit = (std::min)(static_cast<std::size_t>(available - offset), std::size_t{256});
                std::size_t length = 0;
                while (length < limit && text[length] != 0) ++length;
                self->name.assign(reinterpret_cast<const char*>(text), length);
            }
        }
    }
    if (self->name.empty()) self->name = file.filename().string();
    name = self->name;
    return self;
}

void wasm_destroy(void* context) {
    auto* self = static_cast<WasmPlugin*>(context);
    if (!self) return;
    if (!self->failed && self->guest_ctx) {
        wasmtime_val_t arg{};
        arg.kind = WASMTIME_I64;
        arg.of.i64 = static_cast<std::int64_t>(self->guest_ctx);
        std::string why;
        (void)call(self, &self->f_destroy, &arg, 1, nullptr, 0, why);
    }
    free_wasm(self);
}

namespace {

void table_destroy(void* context) { wasm_destroy(context); }

void table_step(void* context, double dt, const DtreTrainInputs* inputs, DtreTrainOutputs* outputs) {
    auto* self = static_cast<WasmPlugin*>(context);
    if (!self || self->failed || !inputs || !outputs) return;
    std::string why;
    if (!self->guest_ctx || !write_mem(self, self->io_inputs, inputs, sizeof(DtreTrainInputs), &why) ||
        !write_mem(self, self->io_outputs, outputs, sizeof(DtreTrainOutputs), &why)) {
        self->failed = true;
        self->failure = "step: " + (why.empty() ? "no plugin context" : why);
        return;
    }
    wasmtime_val_t args[4]{};
    args[0].kind = WASMTIME_I64;
    args[0].of.i64 = static_cast<std::int64_t>(self->guest_ctx);
    args[1].kind = WASMTIME_F64;
    args[1].of.f64 = dt;
    args[2].kind = WASMTIME_I64;
    args[2].of.i64 = static_cast<std::int64_t>(self->io_inputs);
    args[3].kind = WASMTIME_I64;
    args[3].of.i64 = static_cast<std::int64_t>(self->io_outputs);
    if (!call(self, &self->f_step, args, 4, nullptr, 0, why)) {
        self->failed = true;
        self->failure = "step: " + why;
        return;
    }
    if (!read_mem(self, self->io_outputs, outputs, sizeof(DtreTrainOutputs), &why)) {
        self->failed = true;
        self->failure = "step: " + why;
    }
}

std::int32_t table_request(void* context, DtreHandle control, float from, float to) {
    auto* self = static_cast<WasmPlugin*>(context);
    if (!self || self->failed || !self->guest_ctx) return 0;
    if (!self->has_request) return 1;
    wasmtime_val_t args[4]{};
    args[0].kind = WASMTIME_I64;
    args[0].of.i64 = static_cast<std::int64_t>(self->guest_ctx);
    args[1].kind = WASMTIME_I32;
    args[1].of.i32 = control;
    args[2].kind = WASMTIME_F32;
    args[2].of.f32 = from;
    args[3].kind = WASMTIME_F32;
    args[3].of.f32 = to;
    wasmtime_val_t result{};
    std::string why;
    if (!call(self, &self->f_request, args, 4, &result, 1, why)) {
        self->failed = true;
        self->failure = "control_request: " + why;
        return 0;
    }
    return result.kind == WASMTIME_I32 ? result.of.i32 : 0;
}

void table_changed(void* context, DtreHandle control, float previous) {
    auto* self = static_cast<WasmPlugin*>(context);
    if (!self || self->failed || !self->guest_ctx || !self->has_changed) return;
    wasmtime_val_t args[3]{};
    args[0].kind = WASMTIME_I64;
    args[0].of.i64 = static_cast<std::int64_t>(self->guest_ctx);
    args[1].kind = WASMTIME_I32;
    args[1].of.i32 = control;
    args[2].kind = WASMTIME_F32;
    args[2].of.f32 = previous;
    std::string why;
    if (!call(self, &self->f_changed, args, 3, nullptr, 0, why)) {
        self->failed = true;
        self->failure = "control_changed: " + why;
    }
}

} // namespace

const DtreTrainPlugin& wasm_table() {
    static const DtreTrainPlugin table{.size = sizeof(DtreTrainPlugin),
                                       .api_version = DTRE_TRAIN_API_VERSION,
                                       .name = "WebAssembly",
                                       .create = nullptr,
                                       .destroy = table_destroy,
                                       .step = table_step,
                                       .control_request = table_request,
                                       .control_changed = table_changed};
    return table;
}

bool wasm_failed(const void* context) noexcept {
    const auto* self = static_cast<const WasmPlugin*>(context);
    return self && self->failed;
}

std::string wasm_failure(const void* context) {
    const auto* self = static_cast<const WasmPlugin*>(context);
    return self ? self->failure : std::string();
}

} // namespace openrts::trainplugin::detail
