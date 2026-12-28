# `@native` Annotation in Aegis Engine

The `@native` annotation compiles a strictly typed GDScript `static func` ahead of time into native C++17 (ABI `aegis_abi_v5`). Compilation runs in the background via `WorkerThreadPool` so the editor stays responsive. If a function uses unsupported constructs or no compiler/prebuilt library is available, execution transparently falls back to `GDScriptVM`.

## Quick Start

```gdscript
extends Node

@native
static func update_positions(
	delta: float,
	positions: PackedVector2Array,
	velocities: PackedVector2Array
) -> void:
	var count: int = positions.size()
	for i in range(count):
		positions[i] += velocities[i] * delta
```

`@native` gives the biggest speedup on tight numeric and vector loops over parallel `Packed*Array` buffers (SoA layout). Keep scene tree, node, signal, and string manipulation in regular GDScript.

## Signature Requirements

- Must be declared as a `static func` annotated with `@native`.
- `vararg` parameters and coroutines (`await`) are not supported.
- All parameters and the return type must use an explicit supported built-in type (`void` is also allowed for the return type).

## Supported Types

| GDScript Type | C++ Representation | Parameter | Return |
| --- | --- | :---: | :---: |
| `int` | `int64_t` | Yes | Yes |
| `float` | `double` | Yes | Yes |
| `bool` | `bool` | Yes | Yes |
| `Vector2` | `AegisVec2` (`double x, y`) | Yes | Yes |
| `Vector3` | `AegisVec3` (`double x, y, z`) | Yes | Yes |
| `PackedInt32Array` | `AegisSlice<int32_t>` | Yes | No |
| `PackedInt64Array` | `AegisSlice<int64_t>` | Yes | No |
| `PackedFloat32Array` | `AegisSlice<float>` | Yes | No |
| `PackedFloat64Array` | `AegisSlice<double>` | Yes | No |
| `PackedVector2Array` | `AegisSlice<AegisPackedVec2>` | Yes | No |
| `PackedVector3Array` | `AegisSlice<AegisPackedVec3>` | Yes | No |
| `void` | `void` | No | Yes |

All `Packed*Array` arguments are passed directly via `ptrw()` with zero copying. `AegisPackedVec2` and `AegisPackedVec3` store components as `AegisReal`: `float` by default, or `double` when built with `precision=double` (`REAL_T_IS_DOUBLE`).

## Supported Body Constructs

- **Control flow:** `if` / `else`, `while`, `for i in range(n)` (plus `range(start, stop)` and `range(start, stop, step)`), `break`, `continue`, `return`, `pass`.
- **Local variables:** `var x: Type = ...` with an explicit supported type, plus parameters, local variables, and loop iterators.
- **Operators:**
  - unary `+`, `-`, `!` / `not`, `~`;
  - ternary `a if cond else b`;
  - binary `+`, `-`, `*`, `/`, `%`, `<<`, `>>`, `&`, `|`, `^`, `&&` / `and`, `||` / `or`, `==`, `!=`, `<`, `<=`, `>`, `>=`;
  - assignments `=`, `+=`, `-=`, `*=`, `/=`, `%=`;
  - indexing `arr[i]`, vector components `.x`, `.y`, `.z`, and `as` casts.
- **Constructors & conversions:** `int(x)`, `float(x)`, `Vector2(x, y)`, `Vector3(x, y, z)`.
- **Math functions:** `sin`, `cos`, `sqrt`, `floor`, `ceil`, `round`, `abs`, `pow`, `atan2`, `min`, `max`, `clamp`, `lerp`.
- **Methods:** `.size()` on `Packed*Array`; `.length()`, `.length_squared()`, `.normalized()`, `.dot(v)`, `.cross(v)`, and `.distance_to(v)` on `Vector2` / `Vector3` (plus `.length()`, `.length_squared()`, and `.normalized()` directly on `PackedVector2Array` / `PackedVector3Array` elements).
- **Peer calls:** `@native` functions within the same class can call each other directly.

## Cache & File Layout

| Path | Purpose |
| --- | --- |
| `res://aegis_native/src/<hash>.cpp` | Saved generated C++ sources for rebuilds and cross-export |
| `res://aegis_native/bin/<plat>/<lib>` | Prebuilt shared libraries per platform and `.manifest` |
| `res://.godot/aegis_native/<plat>/` | Editor build cache (`.cpp`, `.obj`, `.cmd`, `vs_path.txt`, `unix_cxx.txt`) |
| `user://aegis_native/<plat>/` | Runtime extraction cache in exported builds (without `TOOLS_ENABLED`) |

The `<hash>` key includes `ABI_VERSION` (`aegis_abi_v5`), `real_t` precision (`f32` or `f64`), the `<os>_<arch>` platform tag, and the generated C++ source, so stale binaries are automatically invalidated when the ABI or precision changes.

To clear cached artifacts manually in the editor, use **Project → Tools → Clear @native Cache**: bound function pointers are reset to `nullptr` and loaded libraries are closed before moving the cache directories to trash.

## Compilers & Exporting Games

A C++ compiler is only required on the developer machine. Exported builds (without `TOOLS_ENABLED`) never invoke a compiler—they load prebuilt libraries from `aegis_native/bin/<plat>/<lib>` (or `<lib>`) next to the executable, falling back to extracting from `res://aegis_native/bin/<plat>/` into `user://aegis_native/<plat>/`.

| Platform | Toolchain | Output & Packaging |
| --- | --- | --- |
| Windows (`windows_x86_64`) | `cl.exe` via `vswhere.exe` (or `zig c++` for `x86_64-windows-gnu`) | `aegis_native/bin/windows_x86_64/<hash>.dll` |
| Linux (`linux_x86_64`, `linux_arm64`) | `CXX` → `c++` → `clang++` → `g++` on host, or `zig c++` when cross-exporting | `aegis_native/bin/<plat>/<hash>.so` |
| macOS (`macos_arm64`, `macos_x86_64`) | Host compiler with `-arch`, or `zig c++` (`aarch64-macos` / `x86_64-macos`) | `aegis_native/bin/<plat>/<hash>.dylib` |
| Android (`android_arm64`, `android_x86_64`, `android_arm32`) | Android NDK `clang++` (API 21, discovered via `ANDROID_NDK_ROOT`, `ANDROID_NDK_HOME`, `ANDROID_HOME/ndk/*`) | `lib<hash>.so` via `add_shared_object()` with ABI tags |
| iOS & Web (`ios`, `web`) | Static linking (`AEGIS_STATIC_LINK`) via `res://aegis_native/src/aegis_static_registry.gen.cpp` | Linked into the export template |

### Export Templates

- Export templates (`target=template_release` / `target=template_debug`) must be built from the Aegis Engine fork with the same `precision` (`float` or `double`) as the editor; stock upstream Godot templates do not support `_native_fn`.
- For Windows, Linux, macOS, and Android, templates do not need to be rebuilt per project—`AegisNativeExportPlugin` compiles any missing binaries from `res://aegis_native/src/` (when `zig` or Android NDK is available) and attaches them via `add_shared_object()`.
- For iOS and Web, exporting generates `res://aegis_native/src/aegis_static_registry.gen.cpp`, which auto-registers every unit through `register_static_entry()` when linked into the export template.

## Fallback Diagnostics

When a function cannot be compiled natively, the engine logs a warning and continues running it in `GDScriptVM`:

```text
@native fallback to GDScriptVM in '<script>::<func>': <reason> (line <N>)
```
