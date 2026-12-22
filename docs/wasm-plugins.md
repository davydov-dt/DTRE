# WebAssembly train plugins

Status: built-in backend (Wasmtime C API, version 52.0.0). A locomotive's
`EngExtended` may name a `.wasm` module instead of a `.dll` or `.luau` one:

```text
EngExtended ( DTRETrainPlugin ( "cab/my_loco.wasm" ) )
```

The old `ORTSTrainPlugin` spelling is still accepted. Native DLL plugins
(`dtre_train_plugin`, and `orts_train_plugin` from older binaries), Luau
plugins, and the legacy RTS DLL bridge through `openrts-dllhost32/64.exe`
are unchanged: the extension selects the backend.

## Kinds of plugins

| `.eng` entry | Runs in | Isolation |
|---|---|---|
| `LibraryModule ( "x.dll" )` | `openrts-dllhost32/64.exe` (legacy RTS ABI) | separate process |
| `DTRETrainPlugin ( "x.dll" )` | in-process native DLL | none (as before) |
| `DTRETrainPlugin ( "x.luau" )` | sandboxed Luau VM | Lua sandbox |
| `DTRETrainPlugin ( "x.wasm" )` | Wasmtime in-process | WebAssembly linear memory |

## WASM ABI

`include/openrts/plugin/dtre_wasm.h` is the ABI; it is the same for wasm32
and 64-bit WebAssembly (`memory64`). Every linear-memory offset in the ABI
is a `uint64_t` and generous offsets are bounds-checked by the host. No host
pointers cross the boundary.

The module imports `dtre.*`: `find_control`, `control`, `set_control`,
`find_indicator`, `set_indicator`, `sound_trigger`, `parameter`, `message`,
`log`. It exports `dtre_wasm_abi_version`, `dtre_alloc`, `dtre_free`,
`dtre_create`, `dtre_destroy`, `dtre_step`, optional `dtre_control_request`,
`dtre_control_changed`, and optional `dtre_name`. WASI imports are not
provided: a module that asks for files, network or clocks is refused at
instantiation.

`DtreTrainInputs` and `DtreTrainOutputs` are scalar-only and have the same
layout on the x64 host and in guests; `DtreWasmSetup` carries the engine
setup without pointers. All structs start with `size` and grow by appending
fields.

## SDK

`include/openrts/plugin/train_plugin.hpp` works unchanged for native DLLs
and WebAssembly: derive from `dtre::Locomotive` and use
`DTRE_TRAIN_PLUGIN(Class, "name")`. Under `__wasm__` the macro exports the
`dtre_*` WebAssembly entry points instead of `dtre_train_plugin`, and
`dtre::Host` calls the WASI-free `dtre` imports rather than host function
pointers.

## Runtime

- Wasmtime is fetched by `cmake/Wasmtime.cmake` unless
  `OPENRTS_WASMTIME_ROOT` points to an extracted C API archive. The runtime
  DLL is copied beside every program linking `openrts_trainplugin`.
- The process has one engine configured for memory64 and Cranelift's speed
  optimisation tier. Compiled modules are cached by content hash; each
  locomotive gets its own store/instance.
- Each plugin gets a 256 MiB linear-memory limit. A trap or failed call
  marks the plugin failed; the car's default module (the keyboard driver in
  the viewer) takes over, as with a failed Luau plugin.
- `fuel` metering is off on the hot step path; the runtime uses the
  optimising compiler and a single `dtre_step` crossing per frame.

## Tests

`openrts_wasm_plugin_test` (local test tree) builds a memory64 module from
WAT at runtime and drives it through `NativeLocomotive::load_wasm`: create,
host imports, step outputs, sounds, messages, control refusal/changed, and
refusal of a non-WebAssembly file.
