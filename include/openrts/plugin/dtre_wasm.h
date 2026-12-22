/*
 * DTRE WebAssembly train plugin ABI (version 1).
 *
 * A .wasm plugin named by EngExtended ( DTRETrainPlugin ( "x.wasm" ) ) runs
 * in-process in Wasmtime, sandboxed: it sees only its own linear memory and
 * the imports declared here. The same binary layout is used by wasm32 and by
 * 64-bit wasm (memory64): every linear-memory offset in the ABI is uint64_t,
 * and all plugin state is reached through those offsets, never host pointers.
 *
 * Host imports (module "dtre"):
 *   find_control(offset, len) -> i32
 *   control(handle) -> f32
 *   set_control(handle, state)
 *   find_indicator(offset, len) -> i32
 *   set_indicator(handle, value, state)
 *   sound_trigger(cab, trigger)
 *   parameter(offset, len, fallback) -> f32
 *   message(kind, offset, len)
 *   log(level, offset, len)
 *
 * Guest exports:
 *   dtre_wasm_abi_version() -> i32
 *   dtre_alloc(size: u64) -> u64
 *   dtre_free(offset: u64, size: u64)
 *   dtre_create(setup: u64, name: u64, name_len: u32) -> u64  (0: failed)
 *   dtre_destroy(ctx: u64)
 *   dtre_step(ctx: u64, dt: f64, inputs: u64, outputs: u64)
 *   dtre_control_request(ctx: u64, handle: i32, from: f32, to: f32) -> i32
 *   dtre_control_changed(ctx: u64, handle: i32, previous: f32)
 *   dtre_name() -> u64  (optional: NUL-terminated UTF-8 in guest memory)
 *
 * The guest allocator lives in the module (wasi-libc malloc or the module's
 * own); the host uses dtre_alloc only to reserve the exchange buffers.
 * Structures are size-first and grow only by appending fields, like
 * train_plugin.h. DtreWasmSetup has no pointer fields.
 */
#ifndef OPENRTS_DTRE_WASM_H
#define OPENRTS_DTRE_WASM_H

#include <stdint.h>

#include <openrts/plugin/train_plugin.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DTRE_WASM_ABI_VERSION 1u
#define DTRE_WASM_IMPORT_MODULE "dtre"

typedef struct DtreWasmSetup {
    uint32_t size;         /* sizeof(DtreWasmSetup) */
    uint32_t engine_kind;  /* 1 electric, 2 diesel */
    uint32_t num_engines;
    uint32_t num_axles;
    float mass;            /* kg */
    uint32_t reserved;
} DtreWasmSetup;

/* The exchange structures are scalar-only, so their layout is the same on
 * the x64 host and in wasm32 / wasm64 guest code. */
#if defined(__cplusplus)
static_assert(sizeof(DtreTrainInputs) == 56, "DtreTrainInputs layout");
static_assert(sizeof(DtreTrainOutputs) == 52, "DtreTrainOutputs layout");
static_assert(sizeof(DtreWasmSetup) == 24, "DtreWasmSetup layout");
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(DtreTrainInputs) == 56, "DtreTrainInputs layout");
_Static_assert(sizeof(DtreTrainOutputs) == 52, "DtreTrainOutputs layout");
_Static_assert(sizeof(DtreWasmSetup) == 24, "DtreWasmSetup layout");
#endif

#if defined(__wasm__)
#if defined(__clang__)
#define DTRE_WASM_IMPORT(name) __attribute__((import_module("dtre"), import_name(#name)))
#define DTRE_WASM_EXPORT(name) __attribute__((export_name(name)))
#else
#define DTRE_WASM_IMPORT(name)
#define DTRE_WASM_EXPORT(name)
#endif

/* Host imports; the SDK calls these, a plugin normally does not. */
extern int32_t dtre_i_find_control(uint64_t name, uint32_t length) DTRE_WASM_IMPORT(find_control);
extern float dtre_i_control(int32_t handle) DTRE_WASM_IMPORT(control);
extern void dtre_i_set_control(int32_t handle, float state) DTRE_WASM_IMPORT(set_control);
extern int32_t dtre_i_find_indicator(uint64_t name, uint32_t length) DTRE_WASM_IMPORT(find_indicator);
extern void dtre_i_set_indicator(int32_t handle, float value, uint32_t state) DTRE_WASM_IMPORT(set_indicator);
extern void dtre_i_sound_trigger(uint32_t cab, uint32_t trigger) DTRE_WASM_IMPORT(sound_trigger);
extern float dtre_i_parameter(uint64_t name, uint32_t length, float fallback) DTRE_WASM_IMPORT(parameter);
extern void dtre_i_message(uint32_t kind, uint64_t text, uint32_t length) DTRE_WASM_IMPORT(message);
extern void dtre_i_log(uint32_t level, uint64_t text, uint32_t length) DTRE_WASM_IMPORT(log);
#endif // __wasm__

#ifdef __cplusplus
}
#endif

#endif // OPENRTS_DTRE_WASM_H
