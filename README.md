# Aegis Engine

<p align="center">
  <img src="misc/logo/aegis_shield.svg" width="148" alt="Aegis Engine">
</p>

<p align="center">
  <strong>Experimental performance-focused fork of Godot Engine (4.9.dev) exploring AI-assisted C++ optimizations.</strong>
</p>

<p align="center">
  <a href="#benchmarks">Benchmarks</a> ·
  <a href="#how-testing-works">Testing</a> ·
  <a href="#building-on-windows">Build</a> ·
  <a href="#optimizations">Optimizations</a> ·
  <a href="#tools">Tools</a> ·
  <a href="LICENSE.txt">MIT License</a>
</p>
  

---

## About Aegis

**Aegis Engine** (`godot-aegis`) is a fork of [Godot Engine](https://godotengine.org) focused on measurable CPU and rendering performance wins using AI-assisted C++ profiling, cache-friendly data layouts, and reduced per-frame overhead—while keeping full project and scene compatibility with upstream Godot.

## Benchmarks

All numbers below come from `tools/aegis_bench_suite.gd` running on the same machine and settings (`Forward+`, `debugger` mode, `VSync` disabled, `max_positional_lights = 0`, `NVIDIA GeForce GTX 1660 SUPER`, Vulkan 1.4.341), comparing base Godot (`656c88bb4`) against Aegis Engine (`c3f6b5ae5`).

| Test | Godot `656c88bb4` | Aegis `c3f6b5ae5` | Frame delta | `rCPU` (Godot → Aegis) |
| :--- | :---: | :---: | :---: | :---: |
| `static_shadows` | `1.4170 ms` (`705.72 FPS`) | **`1.3324 ms`** (`750.50 FPS`) | `-0.0846 ms` (`-5.97%`) | `0.957` → `0.937 ms` |
| `dynamic_lights` | `17.7270 ms` (`56.41 FPS`) | **`9.9471 ms`** (`100.53 FPS`) | **`-7.7799 ms` (`-43.89%`)** | `9.852` → `5.999 ms` |
| `spot_heavy` | `18.6082 ms` (`53.74 FPS`) | **`5.8353 ms`** (`171.37 FPS`) | **`-12.7729 ms` (`-68.64%`)** | `8.621` → `4.768 ms` |
| `alpha_overdraw` | `2.2585 ms` (`442.78 FPS`) | `2.2443 ms` (`445.58 FPS`) | `-0.0142 ms` (`-0.63%`) | `0.254` → `0.249 ms` |
| `physics_3d` | `0.8334 ms` (`1199.92 FPS`) | `0.8561 ms` (`1168.08 FPS`) | `+0.0227 ms` (`+2.72%`, noise) | `0.295` → `0.271 ms` |
| `gdscript_hot_loop` | `2.0984 ms` (`476.56 FPS`) | `2.0022 ms` (`499.44 FPS`) | `-0.0962 ms` (`-4.58%`) | `0.164` → `0.167 ms` |
| `scene_tree_spawn` | `2.0977 ms` (`476.71 FPS`) | `2.1478 ms` (`465.59 FPS`) | `+0.0501 ms` (`+2.39%`, noise) | `0.166` → `0.182 ms` |

## How Testing Works

1. Attach `tools/aegis_bench_suite.gd` to a root `Node3D` in a blank test scene and run it with `VSync` disabled and the Visual Profiler closed.
2. The suite executes 7 deterministic scenarios back-to-back (`static_shadows`, `dynamic_lights`, `spot_heavy`, `alpha_overdraw`, `physics_3d`, `gdscript_hot_loop`, and `scene_tree_spawn`). Every animated light, mesh, and camera angle is driven strictly by the frame index rather than `delta` so trajectories match across different frame rates.
3. Each scenario runs `120` warmup frames followed by `5` passes of `240` measured frames. Render thread timings (`rCPU`, `rGPU`) are sampled every `30` frames instead of every frame to avoid forcing per-frame `RenderingServer` thread synchronization.
4. After each test, the script computes the arithmetic mean frame time, `1% low` FPS, average `rCPU` / `rGPU`, and `physics_query_ms`, appends the row to `user://aegis_bench_suite.csv`, and compares it strictly against prior rows matching the same `test_id`, `renderer`, and run `mode` (`debugger` vs `clean`).
5. Shadow-bound changes are verified visually using `tools/spot_shadow_check.gd` to ensure casters remain shadowed all the way to the spotlight cone boundary. Changes that fail to improve frame time or regress `1% low` FPS are reverted.

## Optimizations

- **Analytical local-space cubemap culling (`servers/rendering/renderer_scene_cull.cpp`)**: replaces per-face `Frustum(cm.get_projection_planes(xform))` construction for `OmniLight3D` shadow cubes with a single inverse-light transform per candidate followed by 6 axis-aligned depth-clamped checks.
- **Parallel positional shadow pre-culling (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: dispatches read-only `DynamicBVH::aabb_query` passes across `WorkerThreadPool` for visible shadow-casting `OmniLight3D` and `SpotLight3D` nodes (`precull_count >= 4`), keeping `light_culler`, `RSG::*` updates, and shadow list assembly ordered on the main thread.
- **Spotlight shadow query fast path (`servers/rendering/renderer_scene_cull.cpp`)**: replaces `convex_query` and `Geometry3D::compute_convex_mesh_points` allocations with bounded `aabb_query` candidate collection followed by `Frustum` testing.
- **Skip redundant light-geometry pairing in Forward+ (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: checks pointer identity and `pair_mask` before `AABB::intersects`, and skips `INDEXER_GEOMETRY` re-pairing when moving standard lights without projectors or soft shadows in clustered renderers where per-mesh light lists are unused.
- **Positional screen-space contact shadows (PR #126848)**: adds opt-in contact shadows for `OmniLight3D` and `SpotLight3D` via `rendering/lights_and_shadows/contact_shadow/max_positional_lights` (default `0`, clamped to `0..16`) with English and Russian documentation entries.

## Tools

Place these scripts in a `_aegis/` folder in the repository root:

```text
_aegis/
├── aegis_bench_suite.gd   # 7-test automated benchmark suite with CSV history & diffs
└── # Coming soon!
```

## Building on Windows

1. Install **Visual Studio** with the *Desktop development with C++* workload and **Python 3**.
2. Run `_aegis/build_aegis.bat` from the repository root (auto-detects `vswhere.exe` / `vcvars64.bat`, installs `scons` and `zstandard` if missing, and builds the editor with `optimize=speed`, `d3d12=no`, `accesskit=no`, and `.scons_cache`).
   * Optional flags: `build_aegis.bat lto`, `build_aegis.bat clean`, `build_aegis.bat noprompt`.
3. Launch the compiled editor with `_aegis/run_aegis.bat`.

For other platforms, see the [official Godot compilation docs](https://godotengine.org).

## Upstream & License

Aegis Engine is derived from [Godot Engine](https://godotengine.org) (originally developed by [Juan Linietsky](https://github.com/reduz), [Ariel Manzur](https://github.com/punto-), and contributors, supported by the [Godot Foundation](https://godot.foundation)) and is distributed under the permissive [MIT license](LICENSE.txt).
