# VitaStage v1.0.0

**Two-thread TBDR recorded render engine for PlayStation Vita source ports, decomps, static recomps, and homebrew — paired with a pure-C11 PC host software renderer for instant visual verification.**

Inspired by [CitroGX](https://github.com/EstebanPdN/CitroGX) and built natively on **VitaGXM**, **VitaCore**, and **VitaBake** under a clean-room **MIT** license.

## Highlights

- **C11 Core + Optional C++20 `hand.hpp`:** Zero-overhead C11 step-recording API (`<vitastage/vitastage.h>`) plus a `constexpr` C++20 fluent wrapper (`<vitastage/hand.hpp>`).
- **Two-Thread SGX543 Deferred Command Building:** Core 0 records flat zero-alloc step arenas; Core 1 (`VitaCore` compute lane) performs 6-plane frustum culling, 30→60 pose interpolation, and parallel `SceGxmDeferredContext` command building for both shadow and main passes.
- **30 Hz → 60 FPS Pose & Vertex Interpolation:** `VstagePose { now, before }`, `VstageMovingVertex` (1/32 fixed-point deltas), automatic camera-cut snapping, and `AUTO` cadence hysteresis.
- **Zero Runtime Shader Stutter:** Ships an embedded **8.7 KB** precompiled `.vgxb` bank of **20 SGX543 `parallel` FP16 shaders** audited by `VitaBake` — unlit, lit, toon cel+rim, metallic Blinn-Phong specular, Fresnel ghost, dual-scroll caustics water, depth-only shadow atlas, bloom, depth AO, DoF, and single-pass composite.
- **Pre-Baked Native Assets:** `.vmsh` resident CDRAM meshes (`tools/vstage_pack.py`) + direct `VitaBake` `.vgxt` pre-swizzled texture loading (`vstage_texture_load_vgxt()`).
- **TBDR-Safe Post-FX Pass Graph:** Pre-main `512×512` depth-only shadow map, hardware 2D `vgxm_transfer_downscale()` bloom/DoF downscaling (zero 3D scene slots), quarter-res depth AO, soft mist, and single-pass composite.
- **Opt-In `VitaGCX` Bridge:** `<vitastage/vitastage_gcx_bridge.h>` lets static recomp ports opt into Core-1 command building and TBDR post-FX without rewriting `GX*` calls.
- **Pure-C11 PC Host Renderer:** Zero GPU dependencies — renders all 4 examples and effects directly to deterministic PNGs on PC in milliseconds.

## Examples (PC PNG + PS Vita VPK)

| Example | Description | Vita Controls |
| :--- | :--- | :--- |
| [01_triangle](examples/01_triangle/main.cpp) | Minimal C++20 `hand.hpp` RGB triangle | `START` exit |
| [02_cube](examples/02_cube/main.c) | C11 lit textured cube with 30→60 interpolation | `CROSS` pause, `START` exit |
| [03_materials](examples/03_materials/main.cpp) | 6-material `.vmsh` robot gallery (Unlit, Lit, Tex+Lit, Toon, Metal, Ghost) + shadows + bloom/AO | `CROSS` pause, `START` exit |
| [04_effects](examples/04_effects/main.cpp) | "Violet Cay" lighthouse island showcase (Shadows, Water, Toon, Metal, Ghost, Bloom, AO, DoF, Mist) | `L/R` time of day, `△` shadows, `□` bloom, `○` AO, `✕` mist/fog, `↑` DoF, `↓` pause, `L-Stick` orbit, `START` exit |

## Building

### PC Host (Unit Tests + PNG Renders)
```bash
cmake -S . -B build-host -G Ninja -DVITASTAGE_HOST_BUILD=ON -DVITASTAGE_BUILD_TESTS=ON
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

### PlayStation Vita (Library + All 4 VPKs)
```bash
cmake -S . -B build-vita -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-vita
```

See [docs/GUIDE.md](docs/GUIDE.md) for architecture details and integration recipes.

## License
MIT — see [LICENSE](LICENSE).
