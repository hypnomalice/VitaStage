# VitaStage

**Two-thread TBDR recorded render engine for PlayStation Vita source ports, decomps, and homebrew — with a pure-C11 PC host software renderer for instant visual verification.**

Inspired by [CitroGX](https://github.com/EstebanPdN/CitroGX) and built natively on **VitaGXM**, **VitaCore**, and **VitaBake** under a clean-room **MIT** license.

## Highlights (Phase 1)

- **C11 Core + Optional C++20 `hand.hpp`:** Zero-overhead C11 step-recording API (`<vitastage/vitastage.h>`) plus an optional `constexpr` C++20 wrapper (`<vitastage/hand.hpp>`).
- **Two-Thread SGX543 Deferred Command Building:** Core 0 records compact flat step entries (`vstage_begin_step` / `vstage_end_step`); Core 1 (`VitaCore` compute lane) culls frustums, interpolates poses, and builds native `SceGxmDeferredContext` command lists in parallel.
- **30 Hz → 60 FPS Pose & Vertex Interpolation:** Pass `VstagePose { now, before }` or `VstageMovingVertex` deltas to interpolate 30 Hz game ticks smoothly to 60 FPS with automatic rotation-cut guards and `AUTO` cadence hysteresis.
- **Zero Runtime Shader Stutter:** Ships an embedded 2.2 KB precompiled `.vgxb` shader bank (baked & audited via `VitaBake`) — 100% SGX543 parallel USSE execution, FP16 fragments, zero `discard` on opaque draws for full TBDR HSR (`1` cycle color / `2` cycle textured).
- **Pure-C11 PC Host Software Renderer:** Builds natively on Linux/WSL/Windows with zero GPU dependencies, runs the exact same step record, and saves deterministic PNGs for CI golden-image testing.

## Building

### PC Host (Tests + PNG Examples)
```bash
cmake -S . -B build-host -G Ninja -DVITASTAGE_HOST_BUILD=ON -DVITASTAGE_BUILD_TESTS=ON
cmake --build build-host
ctest --test-dir build-host --output-on-failure
./build-host/examples/01_triangle/vstage_01_triangle triangle.png
./build-host/examples/02_cube/vstage_02_cube cube_mid.png cube_now.png
```

### PlayStation Vita (Static Library + Example VPKs)
```bash
cmake -S . -B build-vita -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
  -DCMAKE_BUILD_TYPE=Release
cmake --build build-vita
```

## License
MIT — see [LICENSE](LICENSE).
