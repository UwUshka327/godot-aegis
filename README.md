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

All numbers below come from `_aegis/aegis_bench_suite.gd` running on the same machine and settings (`Forward+`, `debugger` mode, `VSync` disabled, `max_positional_lights = 0`, `NVIDIA GeForce GTX 1660 SUPER`, Vulkan 1.4.341), comparing base Godot (`656c88bb4`) against Aegis Engine (`c3f6b5ae5`).

> [!TIP]
> **Key highlights:** `spot_heavy` frame time reduced by **70.6%** (53.7 → **182.6 FPS**), and `dynamic_lights` by **47.5%** (56.4 → **107.4 FPS**).

| Test | Vanilla `656c88bb4` | Aegis (current) | Delta (`mean`) | `1% low` (FPS) | `rCPU` (ms) | `rGPU` (ms) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `static_shadows` | 1.42 ms (705.7 FPS) | **1.23 ms** (813.0 FPS) | **-13.2%** | 647.2 → **720.0** | 0.96 → **0.84** | 0.39 → **0.34** |
| `dynamic_lights` | 17.73 ms (56.4 FPS) | **9.31 ms** (107.4 FPS) | **-47.5%** | 49.3 → **89.9** | 9.85 → **5.80** | 3.94 → **2.73** |
| `spot_heavy` | 18.61 ms (53.7 FPS) | **5.48 ms** (182.6 FPS) | **-70.6%** | 45.4 → **150.0** | 8.62 → **4.53** | 2.06 → **1.38** |
| `alpha_overdraw` | 2.26 ms (442.8 FPS) | **1.84 ms** (542.9 FPS) | **-18.4%** | 415.9 → **540.0** | 0.25 → 0.25 | 1.68 → **1.31** |
| `physics_3d` | 0.83 ms (1199.9 FPS) | **0.76 ms** (1319.9 FPS) | **-9.1%** | 720.0 → 720.0 | 0.30 → **0.24** | 0.10 → **0.09** |
| `gdscript_hot_loop` | 2.10 ms (476.6 FPS) | **1.99 ms** (503.8 FPS) | **-5.4%** | 432.0 → **443.6** | 0.16 → **0.15** | 0.06 → 0.06 |
| `scene_tree_spawn` | 2.10 ms (476.7 FPS) | **2.04 ms** (489.9 FPS) | **-2.7%** | 406.3 → **454.8** | 0.17 → **0.14** | 0.09 → 0.13 |

<details>
<summary><b>Draw calls & objects count (Vanilla → Aegis)</b></summary>

| Test | `draws` | `objs` |
| :--- | :---: | :---: |
| `static_shadows` | 1.6 → 1.6 | 1854.5 → 1854.0 |
| `dynamic_lights` | 156.1 → **143.7** | 7446.3 → **6837.2** |
| `spot_heavy` | 53.9 → **46.8** | 9220.2 → **5583.6** |
| `alpha_overdraw` | 48.0 → 48.0 | 48.0 → 48.0 |
| `physics_3d` | 1.0 → 1.0 | 320.0 → 320.0 |
| `gdscript_hot_loop` | 0.0 → 0.0 | 0.0 → 0.0 |
| `scene_tree_spawn` | 0.0 → 0.0 | 0.0 → 0.0 |

</details>


## How Testing Works

1. Attach `tools/aegis_bench_suite.gd` to a root `Node3D` in a blank test scene and run it with `VSync` disabled and the Visual Profiler closed.
2. The suite executes 7 deterministic scenarios back-to-back (`static_shadows`, `dynamic_lights`, `spot_heavy`, `alpha_overdraw`, `physics_3d`, `gdscript_hot_loop`, and `scene_tree_spawn`). Every animated light, mesh, and camera angle is driven strictly by the frame index rather than `delta` so trajectories match across different frame rates.
3. Each scenario runs `120` warmup frames followed by `5` passes of `240` measured frames. Render thread timings (`rCPU`, `rGPU`) are sampled every `30` frames instead of every frame to avoid forcing per-frame `RenderingServer` thread synchronization.
4. After each test, the script computes the arithmetic mean frame time, `1% low` FPS, average `rCPU` / `rGPU`, and `physics_query_ms`, appends the row to `user://aegis_bench_suite.csv`, and compares it strictly against prior rows matching the same `test_id`, `renderer`, and run `mode` (`debugger` vs `clean`).
5. Shadow-bound changes are verified visually using `tools/spot_shadow_check.gd` to ensure casters remain shadowed all the way to the spotlight cone boundary. Changes that fail to improve frame time or regress `1% low` FPS are reverted.

## Optimizations

- **Analytical local-space cubemap culling (`servers/rendering/renderer_scene_cull.cpp`)**: replaces per-face `Frustum(cm.get_projection_planes(xform))` construction for `OmniLight3D` shadow cubes with a single inverse-light transform per candidate followed by 6 axis-aligned depth-clamped checks.
- **Parallel positional shadow pre-culling (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: dispatches read-only `DynamicBVH::aabb_query` passes across `WorkerThreadPool` for visible shadow-casting `OmniLight3D` (both cube and dual-paraboloid modes) and `SpotLight3D` nodes (`precull_count >= 4`), keeping `light_culler`, `RSG::*` updates, and shadow list assembly ordered on the main thread.
- **Coverage loop invariant hoisting (`servers/rendering/renderer_scene_cull.cpp`)**: caches camera basis vectors, inverse viewport extent, and `Math::deg_to_rad(angle)` once outside the positional light coverage loop across Forward+, Mobile, and Compatibility.
- **Spotlight shadow query fast path (`servers/rendering/renderer_scene_cull.cpp`)**: replaces `convex_query` and `Geometry3D::compute_convex_mesh_points` allocations with bounded `aabb_query` candidate collection followed by `Frustum` testing.
- **Skip redundant light-geometry pairing in Forward+ (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: checks pointer identity and `pair_mask` before `AABB::intersects`, and skips `INDEXER_GEOMETRY` re-pairing when moving standard lights without projectors or soft shadows in clustered renderers where per-mesh light lists are unused.
- **Skip empty transparent pass and mirror shadow pass caching (`render_forward_clustered.cpp`, `render_forward_mobile.h`, `.cpp`, `rasterizer_scene_gles3.cpp`)**: skips the Forward+ transparent pass when `RENDER_LIST_ALPHA` is empty, hoists debug LOD threshold and framebuffer size lookups out of shadow pass appends, and skips sorting when a shadow list has at most one element.
- **Lower unnamed node and raycast overhead (`scene/main/node.cpp`, `modules/godot_physics_3d/godot_space_3d.cpp`)**: avoids copying class name strings when generating default child names, skips empty `exclude` set lookups in `intersect_ray`, and normalizes the winning hit normal once after the loop.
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
2. Run `build_aegis.bat` from the repository root (auto-detects `vswhere.exe` / `vcvars64.bat`, installs `scons` and `zstandard` if missing, and builds the editor with `optimize=speed`, `d3d12=no`, `accesskit=no`, and `.scons_cache`).
   * Optional flags: `build_aegis.bat lto`, `build_aegis.bat clean`, `build_aegis.bat noprompt`.
3. Launch the compiled editor with `run_aegis.bat`.

For other platforms, see the [official Godot compilation docs](https://godotengine.org).

## Upstream & License

Aegis Engine is derived from [Godot Engine](https://godotengine.org) (originally developed by [Juan Linietsky](https://github.com/reduz), [Ariel Manzur](https://github.com/punto-), and contributors, supported by the [Godot Foundation](https://godot.foundation)) and is distributed under the permissive [MIT license](LICENSE.txt).
