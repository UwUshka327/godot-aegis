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
> **Key highlights:** `spot_heavy` frame time reduced by **76.8%** (53.7 → **231.2 FPS**), `dynamic_lights` by **50.0%** (56.4 → **112.9 FPS**), and `gdscript_hot_loop` by **16.2%** (476.6 → **568.4 FPS**).

| Test | Vanilla `656c88bb4` | Aegis (current) | Delta (`mean`) | `1% low` (FPS) | `rCPU` (ms) | `rGPU` (ms) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `static_shadows` | 1.42 ms (705.7 FPS) | **1.22 ms** (818.3 FPS) | **-13.8%** | 647.2 → **712.9** | 0.96 → **0.84** | 0.39 → **0.34** |
| `dynamic_lights` | 17.73 ms (56.4 FPS) | **8.86 ms** (112.9 FPS) | **-50.0%** | 49.3 → **92.0** | 9.85 → **5.34** | 3.94 → **2.61** |
| `spot_heavy` | 18.61 ms (53.7 FPS) | **4.33 ms** (231.2 FPS) | **-76.8%** | 45.4 → **212.6** | 8.62 → **3.32** | 2.06 → **0.87** |
| `alpha_overdraw` | 2.26 ms (442.8 FPS) | **1.85 ms** (539.4 FPS) | **-17.9%** | 415.9 → **521.7** | 0.25 → **0.23** | 1.68 → **1.32** |
| `physics_3d` | 0.83 ms (1199.9 FPS) | **0.75 ms** (1326.0 FPS) | **-9.5%** | 720.0 → 720.0 | 0.30 → **0.25** | 0.10 → **0.09** |
| `gdscript_hot_loop` | 2.10 ms (476.6 FPS) | **1.76 ms** (568.4 FPS) | **-16.2%** | 432.0 → **540.0** | 0.16 → **0.14** | 0.06 → **0.05** |
| `scene_tree_spawn` | 2.10 ms (476.7 FPS) | **1.98 ms** (505.5 FPS) | **-5.7%** | 406.3 → **480.0** | 0.17 → **0.14** | 0.09 → 0.12 |

<details>
<summary><b>Draw calls & objects count (Vanilla → Aegis)</b></summary>

| Test | `draws` | `objs` |
| :--- | :---: | :---: |
| `static_shadows` | 1.6 → 1.6 | 1854.5 → 1853.2 |
| `dynamic_lights` | 156.1 → **144.2** | 7446.3 → **6859.5** |
| `spot_heavy` | 53.9 → **46.2** | 9220.2 → **5524.2** |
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
- **Parallel positional shadow pre-culling (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: dispatches read-only `DynamicBVH::aabb_query` passes, spotlight `Frustum` culling, 6-face `OmniLight3D` cube binning, and 2-half dual-paraboloid binning across `WorkerThreadPool` for visible shadow-casting lights (`precull_count >= 4`), keeping `light_culler`, `RSG::*` updates, and shadow list assembly ordered on the main thread.
- **Coverage loop invariant hoisting (`servers/rendering/renderer_scene_cull.cpp`)**: caches camera basis vectors, inverse viewport extent, and `Math::deg_to_rad(angle)` once outside the positional light coverage loop across Forward+, Mobile, and Compatibility.
- **Spotlight shadow query fast path (`servers/rendering/renderer_scene_cull.cpp`)**: replaces `convex_query` and `Geometry3D::compute_convex_mesh_points` allocations with bounded `aabb_query` candidate collection followed by flat `InstanceBounds` / `Frustum` testing.
- **Skip redundant light-geometry pairing in Forward+ (`servers/rendering/renderer_scene_cull.h`, `.cpp`)**: checks pointer identity and `pair_mask` before `AABB::intersects`, and skips `INDEXER_GEOMETRY` re-pairing when moving standard lights without projectors or soft shadows in clustered renderers where per-mesh light lists are unused.
- **Forward+, cluster builder, pipeline lookup, and light storage (`render_forward_clustered.cpp`, `render_forward_mobile.h`, `.cpp`, `cluster_builder_rd.cpp`, `pipeline_hash_map_rd.h`, `light_storage.cpp`, `rasterizer_scene_gles3.cpp`)**: skips the Forward+ transparent pass when `RENDER_LIST_ALPHA` is empty, skips redundant implementation UBO recomputation and uploads during `shadow_pass` once a slot exists, groups `ClusterBuilderRD::bake_cluster()` elements into instanced draws per shape (`SPHERE`, `CONE`, `BOX`), switches `PipelineHashMapRD` from `RBMap` / `RBSet` to `HashMap` / `HashSet`, deduplicates `shadow_owners` lookups in `LightStorage::update_light_buffers`, and skips empty contact-shadow scans.
- **Graphics backends and 2D rendering (`drivers/vulkan/rendering_device_driver_vulkan.h`, `.cpp`, `drivers/gles3/rasterizer_canvas_gles3.cpp`, `drivers/d3d12/rendering_device_driver_d3d12.cpp`, `servers/rendering/renderer_rd/renderer_canvas_render_rd.cpp`)**: caches bound `VkPipeline` handles per command buffer and uses stack-allocated `ALLOCA_ARRAY` descriptor set lists in Vulkan, caches consecutive checked 2D materials and skips 2D light loops when `p_lights == nullptr` or `light_mask == 0` in RD and GLES3, fixes bone array length checks (`p_bones.size()`) in `request_polygon`, and preserves depth bias and per-attachment blend comparisons in D3D12.
- **GDScript VM, scene tree, and raycast overhead (`modules/gdscript/gdscript.cpp`, `modules/gdscript/gdscript_vm.cpp`, `scene/main/node.cpp`, `modules/godot_physics_3d/godot_space_3d.cpp`)**: uses an inline 16-entry inheritance stack in `GDScriptInstance::notification`, fast-paths `Variant::BOOL` checks in `OPCODE_JUMP_IF` / `OPCODE_JUMP_IF_NOT` and skips redundant `VariantInternal::initialize` in `OPCODE_OPERATOR`, formats viewport ID group suffixes once on node enter/exit, avoids copying class name strings when generating default child names, skips empty `exclude` set lookups in `intersect_ray`, and normalizes the winning hit normal once after the loop.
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
