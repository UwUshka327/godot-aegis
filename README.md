# Aegis Engine

<p align="center">
  <img src="misc/logo/aegis_shield.svg" width="148" alt="Aegis Engine">
</p>

<p align="center">
  <strong>A performance-focused fork of Godot Engine (4.9.dev) where I experiment with C++ tweaks and AOT compilation for GDScript.</strong>
</p>

<p align="center">
  <a href="#benchmarks">Benchmarks</a> ·
  <a href="#native-annotation">@native</a> ·
  <a href="#how-testing-works">Testing</a> ·
  <a href="#what-changed">Changes</a> ·
  <a href="#tools">Tools</a> ·
  <a href="#building-on-windows">Build</a> ·
  <a href="LICENSE.txt">MIT License</a>
</p>

---

## About Aegis

**Aegis Engine** (`godot-aegis`) is my fork of [Godot Engine](https://godotengine.org). The goal is simple: shave real milliseconds off CPU and rendering work through cache-friendly layouts, fewer allocations, and AI-assisted profiling, without breaking regular Godot projects or scenes.

## Benchmarks

Everything below comes from `_aegis/aegis_bench_suite.gd` on the same machine (`Forward+`, `debugger` mode, `VSync` off, `max_positional_lights = 0`, `NVIDIA GeForce GTX 1660 SUPER`, Vulkan 1.4.341), comparing base Godot (`656c88bb4`) with Aegis (`c3f6b5ae5`).

> [!TIP]
> **Biggest wins so far:** `spot_heavy` dropped by **76.0%** (56.6 → **235.4 FPS**), `dynamic_lights` by **48.3%** (58.8 → **113.6 FPS**), and `gdscript_hot_loop` by **6.2%** (509.5 → **543.5 FPS**).

| Test | Vanilla `656c88bb4` | Aegis (current) | Delta (`mean`) | `1% low` (FPS) | `rCPU` (ms) | `rGPU` (ms) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `static_shadows` | 1.34 ms (745.3 FPS) | **1.29 ms** (776.7 FPS) | **-4.0%** | 697.3 → **720.0** | 0.98 → **0.84** | 0.56 → 0.57 |
| `dynamic_lights` | 17.01 ms (58.8 FPS) | **8.80 ms** (113.6 FPS) | **-48.3%** | 50.5 → **96.1** | 9.44 → **5.27** | 4.02 → **2.36** |
| `spot_heavy` | 17.66 ms (56.6 FPS) | **4.25 ms** (235.4 FPS) | **-76.0%** | 47.9 → **209.5** | 8.26 → **3.28** | 4.30 → **0.90** |
| `alpha_overdraw` | 3.94 ms (254.0 FPS) | **3.89 ms** (256.9 FPS) | **-1.2%** | 240.0 → 240.0 | 0.23 → 0.23 | 3.29 → **3.26** |
| `physics_3d` | 0.90 ms (1115.8 FPS) | **0.88 ms** (1142.7 FPS) | **-2.4%** | 720.0 → 720.0 | 0.26 → **0.24** | 0.16 → 0.16 |
| `gdscript_hot_loop` | 1.96 ms (509.5 FPS) | **1.84 ms** (543.5 FPS) | **-6.2%** | 480.0 → **505.3** | 0.16 → **0.14** | 0.08 → 0.08 |
| `scene_tree_spawn` | 2.68 ms (372.5 FPS) | 2.69 ms (372.0 FPS) | +0.1% | 320.1 → **333.0** | 0.16 → 0.17 | 0.20 → 0.21 |

<details>
<summary><b>Draw calls & objects count (Vanilla → Aegis)</b></summary>

| Test | `draws` | `objs` |
| :--- | :---: | :---: |
| `static_shadows` | 1.6 → 1.6 | 1854.3 → 1853.5 |
| `dynamic_lights` | 156.0 → **143.5** | 7440.7 → **6830.6** |
| `spot_heavy` | 54.0 → **46.0** | 9241.9 → **5497.7** |
| `alpha_overdraw` | 48.0 → 48.0 | 48.0 → 48.0 |
| `physics_3d` | 1.0 → 1.0 | 320.0 → 320.0 |
| `gdscript_hot_loop` | 0.0 → 0.0 | 0.0 → 0.0 |
| `scene_tree_spawn` | 0.0 → 0.0 | 0.0 → 0.0 |

</details>

## `@native` Annotation

Put `@native` above a strictly typed `static func` and Aegis compiles it to C++17 in the background (`WorkerThreadPool`), passing `Packed*Array` buffers straight through without copying. If a function uses something unsupported or no compiler is installed, it logs a warning and keeps running in the regular GDScript VM. Players don't need a compiler when exporting—see [`_aegis/native.md`](_aegis/native.md) for supported types, cache paths, and export notes.

## How Testing Works

1. Attach `tools/aegis_bench_suite.gd` to a root `Node3D` in an empty scene, turn `VSync` off, and close the Visual Profiler.
2. The suite runs 7 fixed scenarios in a row (`static_shadows`, `dynamic_lights`, `spot_heavy`, `alpha_overdraw`, `physics_3d`, `gdscript_hot_loop`, and `scene_tree_spawn`). Lights, meshes, and camera angles move by frame index instead of `delta`, so runs stay comparable at any framerate.
3. Each test does `120` warmup frames and `5` passes of `240` measured frames. Render thread numbers (`rCPU`, `rGPU`) are read every `30` frames so the benchmark doesn't stall `RenderingServer` every tick.
4. Results (mean frame time, `1% low` FPS, average `rCPU` / `rGPU`, and `physics_query_ms`) go into `user://aegis_bench_suite.csv` and get compared only against earlier runs with the same `test_id`, `renderer`, and `mode` (`debugger` vs `clean`).
5. Shadow changes are checked visually with `tools/spot_shadow_check.gd` so casters still throw shadows all the way to the spotlight cone edge. Anything that doesn't help frame time or hurts `1% low` gets reverted.

Expect about 0.01–0.03 ms of normal run-to-run noise.

## What Changed

- **Omni & spot shadow culling (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: `OmniLight3D` cubes transform each candidate into light space once and run 6 axis-aligned depth checks instead of building frustums per face. When `precull_count >= 4`, BVH queries and face binning run in parallel on `WorkerThreadPool` while `RSG::*` updates stay ordered on the main thread. Spotlights use bounded `aabb_query` checks instead of allocating convex hull points, and light coverage math hoists camera basis and angle conversions out of the loop.
- **Less light-geometry re-pairing (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: checks pointer identity and `pair_mask` before `AABB::intersects`, and skips `INDEXER_GEOMETRY` updates for moving standard lights without projectors or soft shadows in clustered renderers.
- **Forward+, clusters, pipelines & light storage (`render_forward_clustered.cpp`, `render_forward_mobile.h`, `.cpp`, `cluster_builder_rd.cpp`, `pipeline_hash_map_rd.h`, `light_storage.cpp`, `rasterizer_scene_gles3.cpp`)**: skips empty transparent passes, avoids redoing implementation UBO work during `shadow_pass` once a slot exists, batches `ClusterBuilderRD::bake_cluster()` shapes (`SPHERE`, `CONE`, `BOX`) into instanced draws, switches `PipelineHashMapRD` to `HashMap` / `HashSet`, deduplicates `shadow_owners` in `LightStorage::update_light_buffers`, and skips empty contact-shadow scans.
- **Vulkan, D3D12 & 2D canvas (`drivers/vulkan/rendering_device_driver_vulkan.h`, `.cpp`, `drivers/gles3/rasterizer_canvas_gles3.cpp`, `drivers/d3d12/rendering_device_driver_d3d12.cpp`, `servers/rendering/renderer_rd/renderer_canvas_render_rd.cpp`)**: tracks bound `VkPipeline` handles per command buffer, puts descriptor set lists on the stack with `ALLOCA_ARRAY`, caches repeated 2D materials and skips empty 2D light loops in RD and GLES3, fixes `p_bones.size()` checks in `request_polygon`, and keeps depth bias and per-attachment blend checks intact in D3D12.
- **GDScript VM, scene tree & physics (`modules/gdscript/gdscript.cpp`, `modules/gdscript/gdscript_vm.cpp`, `scene/main/node.cpp`, `modules/godot_physics_3d/godot_space_3d.cpp`)**: adds an inline 16-slot inheritance stack in `GDScriptInstance::notification`, takes a fast path for `Variant::BOOL` jumps, skips extra `VariantInternal::initialize` work in `OPCODE_OPERATOR`, builds viewport ID group suffixes once on enter/exit, avoids extra class-name string copies for child names, skips empty `exclude` lookups in `intersect_ray`, and normalizes only the winning hit normal after the loop.
- **Positional contact shadows (PR #126848)**: opt-in screen-space contact shadows for `OmniLight3D` and `SpotLight3D` via `rendering/lights_and_shadows/contact_shadow/max_positional_lights` (default `0`, clamped to `0..16`), with English and Russian docs.

## Tools

Helper files live in `_aegis/` at the root of the repo:

```text
_aegis/
├── aegis_bench_suite.gd   # 7-test benchmark suite with CSV history and diffs
├── aegis_native_jit.h     # @native C++17 codegen, cache, and cross-build helper
└── native.md              # Docs for @native types, cache paths, and export
```

## Building on Windows

1. Install **Visual Studio** (*Desktop development with C++*) and **Python 3**.
2. Run `build_aegis.bat` from the repo root. It finds `vswhere.exe` / `vcvars64.bat`, installs `scons` and `zstandard` if needed, and builds with `optimize=speed`, `d3d12=no`, `accesskit=no`, and `.scons_cache`.
   * Extra flags: `build_aegis.bat lto`, `build_aegis.bat clean`, `build_aegis.bat noprompt`.
3. Start the editor with `run_aegis.bat`.

For Linux and macOS build steps, check the [Godot compilation docs](https://godotengine.org).

## Upstream & License

Aegis Engine is based on [Godot Engine](https://godotengine.org) (started by [Juan Linietsky](https://github.com/reduz), [Ariel Manzur](https://github.com/punto-), and contributors, backed by the [Godot Foundation](https://godot.foundation)) under the [MIT license](LICENSE.txt).
