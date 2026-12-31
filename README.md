# VitaStage v1.1.0

**Two-thread TBDR recorded render engine for PlayStation Vita source ports, decomps, static recomps, and homebrew — paired with a pure-C11 PC host software renderer for instant visual verification.**

Inspired by [CitroGX](https://github.com/EstebanPdN/CitroGX) and built natively on **VitaGXM**, **VitaCore**, and **VitaBake** under a clean-room **MIT** license.

## Highlights

- **C11 Core + Optional C++20 `hand.hpp`:** Zero-overhead C11 step-recording API (`<vitastage/vitastage.h>`) plus a `constexpr` C++20 fluent wrapper (`<vitastage/hand.hpp>`).
- **Two-Thread SGX543 Deferred Command Building:** Core 0 records flat zero-alloc step arenas and overlaps `vgxm_begin_frame()` with Core 1 (`VitaCore` compute lane), which runs ARMv7 NEON math, main + shadow 6-plane frustum culling, TBDR draw bucketing (`Opaque -> AlphaTest -> Water -> Transparent`), fragment-uniform deduplication, and parallel `SceGxmDeferredContext` command building.
- **30 Hz → 60 FPS Pose & Vertex Interpolation:** `VstagePose { now, before }`, `VstageMovingVertex` (1/32 fixed-point deltas in both main and shadow passes), automatic camera-cut snapping, and `AUTO` cadence hysteresis.
- **Zero Runtime Shader Stutter:** Ships an embedded **11.5 KB** precompiled `.vgxb` bank of **21 SGX543 `parallel` FP16 shaders** audited by `VitaBake` (0 `PER-INST`, 0 dependent texture reads in 3D scene passes) — unlit, lit, toon cel+rim, metallic Blinn-Phong specular, Fresnel ghost, dual-scroll caustics water, static + moving depth-only shadow atlas, bloom, branchless depth AO, DoF, and single-pass composite.
- **Pre-Baked Native Assets:** Hardened `.vmsh` resident CDRAM meshes (`tools/vstage_pack.py`) with bounds/overflow/index validation + direct `VitaBake` `.vgxt` pre-swizzled texture loading (`vstage_texture_load_vgxt()`).
- **TBDR-Safe Lazy Post-FX Pass Graph:** Pre-main `512×512` front-face-culled depth-only shadow map, on-demand lazy render targets (`RGB565` quarter-res bloom/DoF with shared blur scratch, no `DF32M` depth force-store unless AO/DoF/mist is active), branchless depth AO, soft mist, and single-pass composite.
- **Opt-In `VitaGCX` Bridge:** `<vitastage/vitastage_gcx_bridge.h>` lets static recomp ports opt into Core-1 command building and TBDR post-FX with automatic projection deduplication.
- **Pure-C11 PC Host Renderer:** Zero GPU dependencies — renders all 5 examples and effects directly to deterministic PNGs on PC; verified with `-Wall -Wextra -Werror -UNDEBUG` and ASan/UBSan.

## Examples (PC PNG + PS Vita VPK)

| Example | Description | Vita Controls |
| :--- | :--- | :--- |
| [01_triangle](examples/01_triangle/main.cpp) | Minimal C++20 `hand.hpp` RGB triangle | `START` exit |
| [02_cube](examples/02_cube/main.c) | C11 lit textured cube with 30→60 interpolation | `CROSS` pause, `START` exit |
| [03_materials](examples/03_materials/main.cpp) | 6-material `.vmsh` robot gallery (Unlit, Lit, Tex+Lit, Toon, Metal, Ghost) + shadows + bloom/AO | `CROSS` pause, `START` exit |
| [04_effects](examples/04_effects/main.cpp) | "Violet Cay" lighthouse island showcase (Shadows, Water, Toon, Metal, Ghost, Bloom, AO, DoF, Mist) | `L/R` time of day, `△` shadows, `□` bloom, `○` AO, `✕` mist/fog, `↑` DoF, `↓` pause, `L-Stick` orbit, `START` exit |
| [05_stress](examples/05_stress/main.cpp) | 385-object interleaved multi-material stress & telemetry benchmark (shadows + bloom + AO + fog + 30→60 poses) | `START` exit |

### Real PS Vita Hardware Benchmark (`05_stress`, `VSTG00005`, 120-frame avg)
- **v1.0.0 → v1.1.0:** Core-1 command-list build **3.494 ms → 2.250 ms** (**-35.6%**, 1.55× faster), shadow draws **288 → 127** (**-55.9%**), `CPU0` **2.78% → 0.34%**, locked **60 FPS** (`59.995 FPS`).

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
