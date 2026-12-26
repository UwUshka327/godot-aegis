# Aegis Engine

<p align="center">
  <img src="misc/logo/aegis_shield.svg" width="148" alt="Aegis Engine">
</p>

<p align="center">
  <strong>Experimental performance-focused fork of Godot Engine (4.9.dev) exploring AI-assisted C++ optimizations.</strong>
</p>

<p align="center">
  <a href="#benchmarks">Benchmarks</a> ·
  <a href="#key-optimizations">Optimizations</a> ·
  <a href="#building-on-windows">Build</a> ·
  <a href="LICENSE.txt">MIT License</a>
</p>

---

## About Aegis

**Aegis Engine** (`godot-aegis`) is a fork of [Godot Engine](https://godotengine.org) focused on measurable CPU and rendering performance wins using AI-assisted C++ profiling, cache-friendly data layouts, and reduced per-frame overhead—while keeping full project and scene compatibility with upstream Godot.

## Benchmarks

Stress test scene (`Forward+`, Vulkan 1.4.341, `AMD FX-4330 Quad-Core`, `NVIDIA GeForce GTX 1660 SUPER`, 5 passes with 5% trimmed mean and median):
* `15,000` static `MeshInstance3D` nodes sharing a `BoxMesh`
* `60` shadow-casting `OmniLight3D` nodes (`omni_range = 25.0`)
* `80` `GPUParticles3D` nodes (`amount = 16`)
* Fixed-step `360°` camera rotation with VSync disabled (base commit `656c88bb4`)

| Metric | Upstream Godot (`median x5`) | Aegis Engine (`median x5`) | Delta |
| :--- | :---: | :---: | :---: |
| **Frame Time (trimmed)** | `11.671 ms` | `9.365 ms` | **`-2.306 ms` (`-19.8%`)** |
| **Average FPS** | `85.7 FPS` | `106.8 FPS` | **`+21.1 FPS` (`+24.6%`)** |
| **1% Low FPS** | `68.8 FPS` | `88.1 FPS` | **`+19.3 FPS` (`+28.1%`)** |
| **Render CPU (`rCPU`)** | `9.03 ms` | `6.74 ms` | **`-2.29 ms` (`-25.4%`)** |
| **Render GPU (`rGPU`)** | `1.74 ms` | `1.75 ms` | `+0.01 ms` |
| **Draw Calls / Objects** | `331` / `7608` | `337` / `7593` | Same scene |

## Key Optimizations

* **OmniLight shadow culling (`servers/rendering/renderer_scene_cull.cpp`)** — replaces 6 per-face `DynamicBVH::convex_query` traversals and `Geometry3D::compute_convex_mesh_points` allocations with a single `aabb_query` per light, precomputed cube-face bases, flat `thread_local` candidate buffers, and skipping frustum construction when a face has zero candidates (with the same single-query pattern applied to dual-paraboloid mode).
* **Forward+ render lists & shadow passes (`servers/rendering/renderer_rd/forward_clustered/`)** — caches compressed surface AABB, UV scale, LOD flag, and vertex count inside `GeometryInstanceSurfaceDataCache`; writes instance data directly to mapped GPU memory linearly (avoiding write-combined contention); adds LSD radix sort skipping constant key bytes; pre-reserves render list capacity; hoists `shadow_atlas_update` out of the per-face loop and defers cubemap atlas rect math until finalization (`p_pass == 5`).
* **Storage & cluster builder cleanup (`mesh_storage.h`, `light_storage.cpp`, `cluster_builder_rd.cpp`, `renderer_scene_render_rd.cpp`)** — hoists division out of `mesh_surface_get_lod`, uses squared-distance rejection before `Math::sqrt` in light updates, and skips redundant vertex/index array rebinds for consecutive lights sharing the same cluster volume shape.

## Building on Windows

1. Install **Visual Studio** with the *Desktop development with C++* workload and **Python 3**.
2. Run `build_aegis.bat` from the repository root (auto-detects `vswhere.exe` / `vcvars64.bat`, installs `scons` and `zstandard` if missing, and builds the editor with `optimize=speed`, `d3d12=no`, `accesskit=no`, and `.scons_cache`).
   * Optional flags: `build_aegis.bat lto`, `build_aegis.bat clean`, `build_aegis.bat noprompt`.
3. Launch the compiled editor with `run_aegis.bat`.

For other platforms, see the [official Godot compilation docs](https://godotengine.org).

## Upstream & License

Aegis Engine is derived from [Godot Engine](https://godotengine.org) (originally developed by [Juan Linietsky](https://github.com), [Ariel Manzur](https://github.com), and contributors, supported by the [Godot Foundation](https://godot.foundation)) and is distributed under the permissive [MIT license](LICENSE.txt).
